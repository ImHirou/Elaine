# SPDX-License-Identifier: GPL-3.0-or-later
"""The bee and its hive (src/server/mobs/mob_bee.cpp, src/server/blocks/hives.cpp): what a tag says of one, whom and what lets it out
and keeps it in, what it is in a hive and out of it again, its sting by the difficulty, the flowers that do something to it, what it
grows, who is angered by a hive. Where it flies, and when it goes to a flower, are drawn: a bee here has no speed, or no AI."""
import mcproto as mc

PARTS = {"bee"}

STILL = 'NoGravity:1b,attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:flying_speed",base:0d}]'
KEYS = ("HasNectar", "HasStung", "TicksSincePollination", "CannotEnterHiveTicks", "CropsGrownSincePollination", "hive_pos", "flower_pos",
        "angry_at", "NoGravity", "Age")


def shown(said) -> str:
    """A text and its children."""
    if isinstance(said, dict):
        return str(said.get("text", "")) + "".join(shown(part) for part in said.get("extra", []))
    return str(said)


def record(p) -> dict:
    lock, a, w, at = p.lock, p.a, p.w, p.at
    out: list = []
    known = [0]         # how many had been shown before the hive was put
    made = [0]          # (a tag and a UUID of its own for each: what was put away may be there for a while yet)
    x, y, z = w((8, 0, 8))

    def begin(time: int = 1000, weather: str = "clear") -> None:
        p.away()
        p.clear_plot()
        for line in ("difficulty normal", f"time set {time}", f"weather {weather}", f"gamemode creative {p.name_b}",
                     "tp %s %r %d %r" % (p.name_b, *p.park)):
            lock.console(line)
        lock.sync()
        a.absorb()

    def bee(more: str = "", dx: float = 0.5, dy: float = 1.0, dz: float = 0.5) -> str:
        return p.summon_even("bee", x + dx, y + dy, z + dz, more)[1]

    def here(tag: str, keys=KEYS) -> dict:
        return {key: p.of_tag(tag, key) for key in keys}

    def put(local: tuple, block: str) -> None:
        lock.console(f"setblock {at(local)} minecraft:{block}")

    def answered(line: str) -> dict:
        """What an operator is answered."""
        mark = len(a.log)
        a.c.send("chat_command", mc.mc_str(line))
        lock.sync()
        said = [mc.Reader(bytes.fromhex(data)).nbt() for kind, data in a.log[mark:] if kind == "system_chat"]
        return next((s for s in said if isinstance(s, dict) and str(s.get("translate", "")).startswith("commands.")), {})

    def of_block(local: tuple, path: str) -> str | None:
        said = answered(f"data get block {at(local)} {path}")
        return shown(said["with"][-1]) if said.get("translate") == "commands.data.block.query" else None

    def place(local: tuple) -> str:
        return "[I;%d,%d,%d]" % w(local)

    # (No crop grows by itself, and no farmland dries under one.)
    lock.console("gamerule minecraft:random_tick_speed 0")

    # ---- what a tag says
    for name, said in (("nothing", ""), ("all of it", f",HasNectar:1b,HasStung:1b,TicksSincePollination:7,CannotEnterHiveTicks:9,"
                                                      f"CropsGrownSincePollination:3,hive_pos:{place((1, 0, 1))},flower_pos:{place((2, 0, 2))}"),
                       ("numbers of other kinds", ",HasNectar:256,HasStung:0.5d,TicksSincePollination:3.9f,CannotEnterHiveTicks:-5L"),
                       ("places that are none", ',hive_pos:[I;1,2],flower_pos:"here"'), ("a place of doubles", ",flower_pos:[1.9d,2.1d,-3.5d]"),
                       ("the least number", ",TicksSincePollination:-2147483648,CropsGrownSincePollination:2147483647")):
        begin()
        tag = bee(",NoAI:1b" + said)
        out.append((f"a bee whose tag says {name}", here(tag)))

    # ---- in a hive, and out of it: by the hour, the rain, what is before it
    def hive(more: str = "", kind: str = "beehive", been: int = 0, least: int = 5, inside: str = "", state: str = "facing=north") -> None:
        made[0] += 1
        a.absorb()
        known[0] = len(a.added)
        put((8, 1, 8), "air")
        put((8, 1, 8), f'{kind}[{state}]{{bees:[{{entity_data:{{id:"minecraft:bee",NoAI:1b,Tags:["out{made[0]}"]{inside}}},'
                       f"ticks_in_hive:{been},min_ticks_in_hive:{least}}}]{more}}}")
        lock.sync()

    def outside() -> dict:
        tag = f"out{made[0]}"
        state = p.asked(tag)
        a.absorb()
        # (Where it is, and where whoever sees it was shown it first.)
        first = [[round(c - o, 9) for c, o in zip(a.mobs[eid][1], (x, y, z))] for eid in p.new_of("kBee", known[0])]
        return {"out": state is not None, "shown at": first,
                **({"at": [round(c - o, 9) for c, o in zip(state["pos"], (x, y, z))], **here(tag)} if state else {})}

    # (It is out in the seventh tick or in the last of the twelve, or it is not: on which side of the hour that falls is to a tick.)
    for time in (1000, *range(12531, 12539), 18000, *range(23445, 23452)):
        begin(time)
        hive()
        lock.run(12)
        out.append((f"a bee whose time is up twelve ticks from {time} on", {"out": outside()["out"]}))
    begin(weather="rain")
    lock.run(5)
    hive()
    lock.run(12)
    out.append(("a bee whose time is up in the rain", {"out": outside()["out"]}))
    lock.console("weather clear")
    lock.run(40)        # (it goes on raining for as long as it has rained: the level falls as it rose)
    for before in ("stone", "oak_slab", "short_grass", "water", "white_carpet"):
        begin()
        put((8, 1, 7), before)
        hive()
        lock.run(12)
        out.append((f"a bee behind {before}", {"out": outside()["out"]}))
    for name, inside, been in (("a grown one", "", 0), ("a young one", ",Age:-1000", 100), ("one that is nearly grown", ",Age:-50", 100),
                               ("one that has had young", ",Age:400,InLove:0", 100), ("one that is kept young", ",Age:-1000,AgeLocked:1b", 100),
                               ("one with nectar", ",HasNectar:1b,CropsGrownSincePollination:4", 0), ("one that has stung", ",HasStung:1b", 0)):
        for facing in ("north", "east") if not inside else ("north",):
            begin()
            hive(inside=inside, been=been, state=f"facing={facing}")
            lock.run(7 if been == 0 else 1)
            out.append((f"{name} out of a hive that faces {facing}", outside()))

    # ---- on its way to its flower, from rest: along an axis, and where neither axis gives it three thousandths of a block a tick,
    # which is what LivingEntity.aiStep takes for standing still (it crawls)
    for name, dx, dz in (("along an axis", 3.0, 0.0), ("at a slant", 3.0, 1.0), ("at a wider one", 2.5, 2.0), ("across", 2.5, 2.5), ("across, the other way", -2.5, 2.5)):
        begin()
        put((8, 0, 8), "poppy")
        eid, tag = p.summon_even("bee", x + 0.5 + dx, y + 0.6, z + 0.5 + dz, f",{STILL}")
        for _ in range(80):
            lock.run(1)
            if "BeePollinateGoal" in p.running(eid):
                break
        lock.run(3)         # (...and it has turned to it)
        lock.console(f"attribute @e[tag={tag},limit=1] minecraft:flying_speed base set 0.6")
        lock.sync()
        way = {}
        for ticks in (1, 1, 3, 5, 10, 20):
            lock.run(ticks)
            state = p.asked(tag)
            way[f"{len(way)}: {ticks} on"] = state and [c - o for c, o in zip(state["pos"], (x, y, z))]
        out.append((f"a bee and a flower {name}", way))

    # ---- one goes in: what the hive has of it
    for name, more, bees, extra in (("with nectar", ",HasNectar:1b", 0, None), ("that is tired of looking", ",TicksSincePollination:3601", 2, None),
                                    ("that is not", ",TicksSincePollination:100", 0, None), ("into a full one", ",HasNectar:1b", 3, None),
                                    ("beside a fire", ",HasNectar:1b", 0, "fire"), ("that was let out calm", ",HasNectar:1b,CannotEnterHiveTicks:200", 0, None),
                                    ("that has stung", ",HasNectar:1b,HasStung:1b", 0, None)):
        begin()
        if extra:
            put((9, 0, 8), "netherrack")
            put((9, 1, 8), extra)
        inside = '{entity_data:{id:"minecraft:bee"},ticks_in_hive:0,min_ticks_in_hive:100000}'
        put((8, 1, 8), f"beehive[facing=north]{{bees:[{','.join([inside] * bees)}]}}")
        tag = bee(f"{more},{STILL},hive_pos:{place((8, 1, 8))},flower_pos:{place((3, 0, 3))}", 0.5, 1.2, -0.4)
        lock.run(4)
        got = {"in": p.asked(tag) is None}
        for key in ("bees[%d].min_ticks_in_hive" % bees, "bees[%d].entity_data.HasNectar" % bees, "bees[%d].entity_data.hive_pos" % bees,
                    "bees[%d].entity_data.Pos" % bees, "bees[%d].entity_data.TicksSincePollination" % bees, "flower_pos"):
            got[key] = of_block((8, 1, 8), key)
        out.append((f"a bee {name} at its hive", got))

    # ---- its sting, by the difficulty
    for level in ("peaceful", "easy", "normal", "hard"):
        begin()
        lock.console(f"difficulty {level}")
        # (Its UUID is the one it was made with: two cows of one are none.)
        cow = p.summon_even("cow", x + 1.5, y, z + 0.5, ",NoAI:1b,Health:10f")[1]
        tag = bee(f",{STILL},last_hurt_by_mob:{p.of_tag(cow, 'UUID').replace(' ', '')},ticks_since_last_hurt_by_mob:1", 0.6, 0.5, 0.5)
        lock.run(30)
        out.append((f"a bee and a cow that hurt it, on {level}", {
            "health": p.of_tag(cow, "Health"), "effects": p.of_tag(cow, "active_effects[0].id"), "stung": p.of_tag(tag, "HasStung"),
            "anger": p.of_tag(tag, "anger_end_time") == "-1L", "at": p.of_tag(tag, "angry_at") is None}))

    # ---- in a flower
    for flower in ("open_eyeblossom", "closed_eyeblossom", "wither_rose", "poppy"):
        for level in ("normal", "peaceful"):
            begin()
            lock.console(f"difficulty {level}")
            put((8, 0, 8), flower)
            tag = bee(f",{STILL}", 0.5, 0.1, 0.5)
            lock.run(3)
            out.append((f"a bee in a {flower}, on {level}", {"id": p.of_tag(tag, "active_effects[0].id"),
                                                              "ticks": p.of_tag(tag, "active_effects[0].duration")}))

    # ---- what it grows: once, which is its tenth
    for block, under, then in (("wheat[age=2]", "farmland", "wheat[age=3]"), ("wheat[age=7]", "farmland", "wheat[age=7]"),
                               ("beetroots[age=2]", "farmland", "beetroots[age=3]"), ("carrots[age=0]", "farmland", "carrots[age=1]"),
                               ("torchflower_crop[age=0]", "farmland", "torchflower_crop[age=1]"),
                               ("torchflower_crop[age=1]", "farmland", "torchflower"), ("pitcher_crop[age=0]", "farmland", "pitcher_crop[age=0]"),
                               ("melon_stem[age=6]", "farmland", "melon_stem[age=7]"), ("pumpkin_stem[age=7]", "farmland", "pumpkin_stem[age=7]"),
                               ("sweet_berry_bush[age=1]", "grass_block", "sweet_berry_bush[age=2]"),
                               ("sweet_berry_bush[age=3]", "grass_block", "sweet_berry_bush[age=3]"),
                               ("nether_wart[age=0]", "soul_sand", "nether_wart[age=0]")):
        begin()
        put((14, 1, 14), "beehive")
        put((8, -1, 8), under)
        put((8, 0, 8), block)
        tag = bee(f",{STILL},HasNectar:1b,CropsGrownSincePollination:9,hive_pos:{place((14, 1, 14))}", 0.5, 1.2, 0.5)
        lock.run(600)
        grown = p.of_tag(tag, "CropsGrownSincePollination")
        # (Whether it is that: a fill that replaces nothing else says so.)
        said = answered(f"fill {at((8, 0, 8))} {at((8, 0, 8))} minecraft:bedrock replace minecraft:{then}").get("translate")
        out.append((f"a bee over {block}", {"grown": grown, f"is {then}": said}))

    begin()
    lock.console("gamerule minecraft:random_tick_speed 3")
    return {"bee": out}
