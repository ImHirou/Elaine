# SPDX-License-Identifier: GPL-3.0-or-later
"""Dimensions that a data pack brings (docs/conventions/data-packs.md, "Dimensions"): what a client is told of each as it comes there, what stands
in it, what a line says of one, and where its portals and its dead go. The pack has to lie in the world from its first start on:

    tools/vanilla/compare.py records_probe -k worlds_ --pack tools/vanilla/packs/worlds

What of vanilla's is chance is left out: in which order its levels are made, and so named. What a dimension of layers has of features and
structures is structure_probe.py's (`ported --pack=tools/vanilla/packs/layers_plains`...); that noise makes the ground block for block,
terrain_probe.py's."""
import struct
import time

PARTS = {"worlds_told", "worlds_ground", "worlds_lines", "worlds_ways"}
SPACE = "probe_worlds:"
ALL = ("arena", "below", "every", "nothing", "other", "towns")
OVERWORLD = "minecraft:overworld"
PATIENCE = 60       # seconds


def record(p) -> dict:
    out = {part: p.steps(part) for part in PARTS if not p.only or part in p.only}
    a, b = p.a, p.b
    home = p.at(0, 0, 0)

    def crosses(line: str, dimension: str) -> dict:
        """A line of the console's that sends A into another dimension, as far as she has the chunks about her: what she is told of the level."""
        before = len(a.respawns)
        p.console(line)
        ends = time.time() + PATIENCE
        while not (len(a.respawns) > before and a.dimension == dimension):
            assert time.time() < ends, f"{line}: she never came to {dimension}"
            p.run(1)
        p.lock.chunks(a)
        a.send("player_loaded")
        for _ in range(5):
            p.sync()
        told = dict(a.respawns[-1])
        told["dimension_type"] = a.registries["minecraft:dimension_type"][told["dimension_type"]]
        del told["seed"]        # (each server's world has one of its own)
        return told

    def to(name: str, x: float, y: float, z: float) -> dict:
        return crosses(f"execute in {SPACE}{name} run tp {a.name} {x} {y} {z} 0 0", SPACE + name)

    def back() -> None:
        if a.dimension != OVERWORLD:
            crosses(f"execute in {OVERWORLD} run tp {a.name} {home[0] - 1.5} {home[1]} {home[2] + 0.5} 0 0", OVERWORLD)

    def column(x: int, z: int) -> list:
        """The blocks of a column from the bottom up, those that are alike in one. (Of a level as high as the client's own: from -64 up.)"""
        runs = []
        for y in range(-64, 320):
            state = a.block_at((x, y, z))
            if not runs or runs[-1][0] != state:
                runs.append([state, y, y])
            runs[-1][2] = y
        return [f"{state}: {low}..{high}" for state, low, high in runs]

    if "worlds_told" in out:
        steps = out["worlds_told"]
        steps.append(("a login", {"levels": sorted(a.joined["dimensions"]), "flat": a.joined["is_flat"], "debug": a.joined["is_debug"], "sea": a.joined["sea_level"]}))
        for name in ALL:
            mark = len(a.log)
            told = to(name, 8.5, 100, 8.5)
            news = [(kind, data) for kind, data in a.log[mark:] if kind in ("initialize_border", "set_default_spawn_position", "game_event", "change_difficulty")]
            steps.append((f"coming to {name}", {"told": told, "at": list(a.pos), "news": sorted(set(news))}))
        back()

    if "worlds_ground" in out:
        steps = out["worlds_ground"]
        for name, places in (("arena", ((8, 8), (-300, 41))), ("nothing", ((8, 8), (9, 8), (24, 8), (25, 25))),
                             ("every", ((1, 1), (1, 3), (3, 1), (21, 33), (30, 30), (-3, 3)))):
            for x, z in places:
                to(name, x + 0.5, 200, z + 0.5) if a.dimension != SPACE + name else p.console(f"execute in {SPACE}{name} run tp {a.name} {x + 0.5} 200 {z + 0.5}")
                p.sync()
                p.lock.chunks(a)
                p.sync()
                steps.append((f"{name}, {x} {z}", {"column": column(x, z), "biome": p.said(a, f"execute if biome {x} 0 {z} #minecraft:is_overworld")}))
        to("below", 8.5, 100, 8.5)      # (a level that begins at nought: by what a line says)
        for y in (-1, 0, 1, 60, 61, 255, 256):
            steps.append((f"below, at {y}", {what: p.said(a, f"execute if block 8 {y} 8 {what}") for what in ("bedrock", "netherrack", "air")}))
        back()

    if "worlds_lines" in out:
        steps = out["worlds_lines"]

        def said(line: str) -> None:
            steps.append((line, {"said": p.said(a, line)}))
        there = f"execute in {SPACE}arena "
        for line in (f"execute in {SPACE}none run seed", "execute in probe_worlds run seed", there + f"if dimension {SPACE}arena", there + f"unless dimension {SPACE}arena",
                     f"execute if dimension {SPACE}arena", there + "run setblock 0 -50 0 stone", there + "run forceload query", there + "run forceload add 0 0 40 0",
                     there + "run forceload query", there + "run forceload query 0 0", there + "run worldborder get", there + "run worldborder set 200",
                     there + "run worldborder get", "worldborder get", there + "run worldborder set 59999968", there + "run difficulty", there + "run list"):
            said(line)
        ends = time.time() + PATIENCE
        while "conditional.pass" not in str(p.said(a, there + "if loaded 0 -50 0")):
            assert time.time() < ends, "the arena's chunk never came"
            p.run(5)
        for line in (there + "run setblock 0 -50 0 stone", there + "if block 0 -50 0 stone", f"execute if block {p.w(0, 5, 0)} stone", there + "if biome 0 -50 0 minecraft:desert",
                     there + "run summon minecraft:armor_stand 0.5 -49 0.5 {Tags:[probe_worlds],NoGravity:1b}", "execute if entity @e[tag=probe_worlds]",
                     "execute if entity @e[tag=probe_worlds,distance=0..]", there + "if entity @e[tag=probe_worlds,distance=0..]",
                     "execute as @e[tag=probe_worlds] at @s run tp @s ~1 ~ ~", "data get entity @e[tag=probe_worlds,limit=1] Pos",
                     "execute as @e[tag=probe_worlds] at @s if dimension probe_worlds:arena", "kill @e[tag=probe_worlds]", there + "run forceload remove all"):
            said(line)
        # Eight blocks of the overworld are one of a level of the nether's type, whatever that level is called.
        p.console(f"tp {a.name} 80.5 {home[1]} 160.5 0 0")
        p.sync()
        p.lock.chunks(a)
        for name in ("arena", "below"):
            told = crosses(f"execute as {a.name} at @s in {SPACE}{name} run tp @s ~ 100 ~", SPACE + name)
            steps.append((f"as far as here, in {name}", {"at": list(a.pos), "told": told["dimension"]}))
            back()
            p.console(f"tp {a.name} 80.5 {home[1]} 160.5 0 0")
            p.sync()
            p.lock.chunks(a)
        # (Where a structure is goes by the seed, which each server has its own of: whether there is any is all that is asked.)
        for name in ("arena", "towns", "nothing"):
            for what in ("structure minecraft:village_snowy", "structure minecraft:stronghold", "structure #minecraft:village", "structure minecraft:mansion", "biome minecraft:snowy_plains",
                         "biome minecraft:desert"):
                line = f"execute in {SPACE}{name} positioned 0 0 0 run locate {what}"
                answer = p.said(a, line)
                steps.append((line, {"said": answer if "biome" in what else [[str(m.get("translate")), [m.get("translate") for m in m.get("extra", [])]] for m in answer]}))
        back()

    if "worlds_ways" in out:
        steps = out["worlds_ways"]
        there = f"execute in {SPACE}arena run "

        def goes(name: str, x: float, y: float, z: float) -> None:
            """She is put into a block of the arena's, and is somewhere else some ticks later."""
            before = len(a.respawns)
            p.console(f"{there}tp {a.name} {x} {y} {z} 0 0")
            ends = time.time() + PATIENCE
            while len(a.respawns) == before and time.time() < ends and p.run(1) is None:
                pass
            if len(a.respawns) > before:
                p.lock.chunks(a)
                a.send("player_loaded")
            for _ in range(5):
                p.sync()
            steps.append((name, {"in": a.dimension, "at": list(a.pos)}))
        to("arena", 8.5, -60, 8.5)
        for line in ("fill 20 -61 20 23 -56 20 obsidian", "fill 21 -60 20 22 -57 20 air", "setblock 21 -60 20 fire"):
            p.console(there + line)
        p.run(3)
        steps.append(("a fire in a frame", {"fire": p.said(a, "execute if block 21 -60 20 fire"), "portal": p.said(a, "execute if block 21 -58 20 nether_portal")}))
        p.console(there + "setblock 12 -60 12 end_portal")
        goes("through an end portal", 12.5, -60, 12.5)
        to("arena", 8.5, -60, 8.5)
        p.console(there + "setblock 12 -60 12 air")
        p.console("execute in minecraft:the_nether run forceload add 1 1")
        p.console(there + "setblock 14 -60 14 nether_portal[axis=x]")
        goes("through a portal of the nether's", 14.5, -60, 14.5)
        steps[-1][1].pop("at")      # (where one is made is the nether's ground to say: border_portal, command_probe -k dimension)
        p.console("execute in minecraft:the_nether run forceload remove all")

        def dies(name: str) -> None:
            before = len(a.respawns)
            p.console(f"kill {a.name}")
            p.run(2)
            a.send("client_command", b"\x00")
            ends = time.time() + PATIENCE
            while len(a.respawns) == before:
                assert time.time() < ends, "she never came back"
                p.run(1)
            p.lock.chunks(a)
            a.send("player_loaded")
            for _ in range(5):
                p.sync()
            told = a.respawns[-1]
            steps.append((name, {"in": told["dimension"], "died": told["died_at"], "kept": told["kept"]}))
        to("arena", 8.5, -60, 8.5)
        dies("who dies there comes back in the overworld")
        to("arena", 8.5, -60, 8.5)
        p.console(there + f"spawnpoint {a.name} 30 -60 30")
        dies("...or there, where a line has said so")
        steps[-1][1]["at"] = list(a.pos)
        to("below", 8.5, 62, 8.5)
        dies("...from another of them as well")
        steps[-1][1]["at"] = list(a.pos)
        back()
        p.console(f"spawnpoint {a.name} {home[0] - 2} {home[1]} {home[2]}")
    b.send("move_player_pos", struct.pack(">dddB", *b.pos, 1))
    return out
