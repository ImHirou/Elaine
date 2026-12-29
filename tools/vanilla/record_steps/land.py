# SPDX-License-Identifier: GPL-3.0-or-later
"""The commands that change the land or hold it (server/commands/land.hpp): every way of writing /clone, /fillbiome, /forceload, /place,
/locate biome, /save-all, /save-off and /save-on, once where it does something and once with each of its errors - what is answered, and
what is there behind it, as a client has it. `compare.py records_probe -k land`.

The two servers' worlds have seeds of their own: what is drawn from one - which way a hut looks, which tree it is - is not compared, but
what it is made of."""
import collections
import json
import re
from pathlib import Path

import mcproto as mc

PARTS = {"land_clone", "land_clone_ticks", "land_biome", "land_forceload", "land_place", "land_template", "land_locate", "land_save"}

BIOMES = mc.load_registry("worldgen_biome")


def record(p) -> dict:
    out: dict[str, list] = {part: p.steps(part) for part in PARTS}
    a = p.a

    def wants(part: str) -> bool:
        return not p.only or part in p.only

    path = Path(__file__).resolve().parents[3] / ".cache" / "mc" / mc.META["version"] / "reports" / "blocks.json"
    blocks = {s["id"]: name for name, block in json.loads(path.read_text()).items() for s in block["states"]}
    told_of: dict = {}
    read = [0]

    def news() -> None:
        for name, data in a.log[read[0]:]:
            if name == "block_update":
                pos, state = mc.parse_block_update(mc.Reader(bytes.fromhex(data)))
                told_of[pos] = state
            elif name == "section_blocks_update":
                told_of.update(mc.parse_section_blocks_update(mc.Reader(bytes.fromhex(data))))
        read[0] = len(a.log)

    def block(at: tuple):
        """The state A is shown there: what it was last told of it, else its chunk's."""
        news()
        pos = p.at(*at)
        return told_of[pos] if pos in told_of else a.block_at(pos)

    def row(lo: tuple, hi: tuple) -> list:
        return [block((x, y, z)) for y in range(lo[1], hi[1] + 1) for z in range(lo[2], hi[2] + 1) for x in range(lo[0], hi[0] + 1)]

    def made_of(lo: tuple, hi: tuple) -> dict:
        """How many there are of each block, whichever way it is turned."""
        return dict(sorted(collections.Counter(blocks.get(s, "not there") for s in row(lo, hi)).items()))

    def data(at: tuple, path: str = "") -> list:
        return p.said(a, f"data get block {p.w(*at)} {path}".rstrip())

    def step(part: str, line: str, facts=None, ticks: int = 0) -> None:
        said = p.said(a, line)
        if ticks:
            p.run(ticks)
        name, names = line, {name for name, _ in out[part]}
        for i, base in enumerate(p.at(0, 0, 0)):        # (the place is another in every run)
            name = name.replace(f"{base}", "~XYZ"[i + 1]) if abs(base) > 99 else name
        while name in names:
            name += " (again)"
        out[part].append((name, {"said": said, **(facts() if facts else {})}))

    def put(at: tuple, what: str) -> None:
        p.console(f"setblock {p.w(*at)} {what}")

    def cleared(lo: tuple, hi: tuple) -> None:
        p.console(f"fill {p.w(*lo)} {p.w(*hi)} air")

    # ---------------------------------------------------------------- /clone
    if wants("land_clone"):
        part = "land_clone"

        def set_out() -> None:
            put((0, 0, 0), 'chest[facing=east]{CustomName:"Hoard",Items:[{Slot:3b,id:"minecraft:diamond",count:5}]}')
            put((1, 0, 0), "stone")
            put((2, 0, 0), "torch")
            put((0, 0, 1), 'oak_sign{front_text:{messages:["a","b","",""]}}')
            put((1, 0, 1), "oak_door[half=lower]")
            put((1, 1, 1), "oak_door[half=upper]")
            put((2, 0, 1), "redstone_wire")
        set_out()
        box = f"{p.w(0, 0, 0)} {p.w(2, 1, 1)}"
        look = lambda x, y, z: lambda: {"there": row((x, y, z), (x + 2, y + 1, z + 1)), "here": row((0, 0, 0), (2, 1, 1)), "chest": data((x, y, z)), "sign": data((x, y, z + 1))}
        step(part, f"clone {box} {p.w(0, 0, 4)}", look(0, 0, 4), 2)
        step(part, f"clone {box} {p.w(0, 0, 4)}", look(0, 0, 4), 2)
        for n, how in enumerate(("replace", "replace force", "replace normal", "masked", "masked force", "strict", "strict replace", "strict masked normal",
                                 "filtered stone", "filtered #minecraft:doors force", 'filtered chest{CustomName:"Hoard"}', "strict filtered torch")):
            x, z = n // 6 * 6, 7 + 3 * (n % 6)
            put((x + 1, 0, z), "bricks")        # (what is masked or filtered away leaves it)
            step(part, f"clone {box} {p.w(x, 0, z)} {how}", look(x, 0, z), 2)
        step(part, f"clone {box} {p.w(1, 0, 0)}")
        step(part, f"clone {box} {p.w(1, 0, 0)} replace normal")
        step(part, f"clone {p.w(0, 0, 4)} {p.w(2, 1, 5)} {p.w(1, 0, 4)} replace force", lambda: {"there": row((0, 0, 4), (3, 1, 5)), "chest": data((1, 0, 4))}, 2)
        step(part, f"clone {p.w(3, 1, 5)} {p.w(1, 0, 4)} {p.w(2, 0, 4)} replace move", lambda: {"there": row((0, 0, 4), (4, 1, 5)), "chest": data((2, 0, 4))}, 2)
        step(part, f"clone {box} {p.w(-6, 0, 0)} strict replace move", lambda: {"there": row((-6, 0, 0), (-4, 1, 1)), "here": row((0, 0, 0), (2, 1, 1)), "chest": data((-6, 0, 0))}, 2)
        step(part, "kill @e[type=item]")
        set_out()
        step(part, f"clone {p.w(0, 5, 0)} {p.w(2, 6, 2)} {p.w(8, 5, 0)}", None, 0)
        step(part, f"clone {p.w(0, 5, 0)} {p.w(2, 6, 2)} {p.w(8, 5, 0)} masked")
        step(part, f"clone {p.w(0, 0, 0)} {p.w(2, 0, 2)} {p.w(8, 5, 0)} filtered diamond_block")
        step(part, f"clone {p.w(-20, 0, -20)} {p.w(20, 40, 20)} {p.w(0, 60, 0)}")
        step(part, f"clone {box} 29999000 0 0")
        step(part, f"clone 29999000 0 0 {p.w(0, 0, 0)} {p.w(0, 0, 0)}")
        step(part, f"clone {p.w(0, -80, 0)} {p.w(0, 0, 0)} {p.w(0, 0, 0)}")
        step(part, f"clone {p.w(0, 0, 0)} {p.w(0, 0, 0)} 40000000 0 0")
        step(part, f"clone {box}")
        step(part, f"clone from minecraft:overworld {box} {p.w(12, 0, 0)}", lambda: {"there": row((12, 0, 0), (14, 1, 1))}, 1)
        step(part, f"clone from minecraft:overworld {box} to minecraft:overworld {p.w(12, 0, 4)} masked", lambda: {"there": row((12, 0, 4), (14, 1, 5))}, 1)
        step(part, f"clone {box} to minecraft:overworld {p.w(12, 0, 8)} strict", lambda: {"there": row((12, 0, 8), (14, 1, 9))}, 1)
        step(part, f"clone from no:where {box} {p.w(12, 0, 0)}")
        step(part, f"clone {box} to no:where {p.w(12, 0, 0)}")
        step(part, f"clone {box} to minecraft:the_nether 29999000 0 0")
        cleared((-8, 0, -2), (20, 4, 28))

    # What is scheduled comes along: a lamp that is about to go out does so in its clone too, a repeater goes on.
    if wants("land_clone_ticks"):
        part = "land_clone_ticks"
        put((0, 0, 0), "redstone_lamp")
        put((1, 0, 0), "redstone_block")
        p.run(4)
        put((1, 0, 0), "air")
        step(part, f"clone {p.w(0, 0, 0)} {p.w(0, 0, 0)} {p.w(0, 0, 4)}")
        for ticks in (2, 1, 1, 1):
            p.run(ticks)
            out[part].append((f"behind {ticks} ticks more, at {len(out[part])}", {"lamps": [block((0, 0, 0)), block((0, 0, 4))]}))
        put((0, 1, 8), "sand")
        put((0, 0, 8), "air")
        step(part, f"clone {p.w(0, 1, 8)} {p.w(0, 1, 8)} {p.w(0, 5, 12)}")
        p.run(30)
        out[part].append(("both have fallen", {"sand": [block((0, y, z)) for y in (0, 1, 5) for z in (8, 12)]}))
        cleared((-1, 0, -1), (2, 6, 13))

    # ---------------------------------------------------------------- /fillbiome
    if wants("land_biome"):
        part = "land_biome"

        def by_block(section: dict) -> list:
            """The biome of each block of a section, by y << 8 | z << 4 | x, in runs. (Where one stands in the palette, and in how many
            bits, is each server's own: vanilla's has more than there are in the section by then.)"""
            runs: list = []
            for at in range(4096):
                name = BIOMES[mc.paletted_get(section, at)]
                if runs and runs[-1][0] == name:
                    runs[-1][1] += 1
                else:
                    runs.append([name, 1])
            return runs

        def told(line: str) -> None:
            mark = len(a.log)

            def facts() -> dict:
                sent = []
                for name, body in a.log[mark:]:
                    if name != "chunks_biomes":
                        continue
                    r = mc.Reader(bytes.fromhex(body))
                    chunks = []
                    for _ in range(r.varint()):
                        r.u64()         # (where: the place is another in every run)
                        inner = mc.Reader(r.take(r.varint()))
                        sections = [mc._paletted(inner, 4096, 9) for _ in range(24)]
                        inner.done()
                        chunks.append([by_block(s) for s in sections])
                    sent.append(chunks)
                return {"sent": sent}
            step(part, line, facts)
        # (A chunk's corner, so that the two servers' boxes lie the same in it.)
        x0, _, z0 = p.at(0, 0, 0)
        cx, cz = (x0 >> 4) * 16, (z0 >> 4) * 16
        told(f"fillbiome {cx} -64 {cz} {cx + 15} -49 {cz + 15} minecraft:desert")
        told(f"fillbiome {cx} -64 {cz} {cx + 15} -49 {cz + 15} minecraft:desert")
        told(f"fillbiome {cx + 1} -62 {cz + 2} {cx + 17} -45 {cz + 9} minecraft:swamp")
        told(f"fillbiome {cx} -64 {cz} {cx + 31} -33 {cz + 15} minecraft:plains replace minecraft:desert")
        told(f"fillbiome {cx} -64 {cz} {cx + 31} -33 {cz + 15} minecraft:taiga replace #minecraft:is_overworld")
        told(f"fillbiome {cx} -64 {cz} {cx + 31} -33 {cz + 15} minecraft:taiga replace #minecraft:is_ocean")
        for i, biome in enumerate(("desert", "swamp", "forest", "beach", "river", "savanna", "badlands", "jungle", "plains", "dark_forest")):
            told(f"fillbiome {cx + i % 4 * 4} {-64 + i // 4 * 4} {cz} {cx + i % 4 * 4} {-64 + i // 4 * 4} {cz + 12} minecraft:{biome}")
        told(f"fillbiome {cx} -64 {cz} {cx + 15} 319 {cz + 15} minecraft:plains")
        told(f"fillbiome {cx} -64 {cz} {cx} -65 {cz} minecraft:plains")
        told(f"fillbiome {cx} -64 {cz} 29999000 0 0 minecraft:plains")
        told(f"fillbiome {cx} -64 {cz} {cx} -64 {cz} minecraft:nowhere")
        told(f"fillbiome {cx} -64 {cz} {cx} -64 {cz} minecraft:plains replace nowhere")
        told(f"fillbiome {cx} -64 {cz} {cx} -64 {cz} minecraft:plains replace #nowhere")
        told(f"fillbiome {cx} -64 {cz} {cx} -64 {cz} minecraft:plains replace")
        for y in range(-64, -16, 16):
            p.console(f"fillbiome {cx} {y} {cz} {cx + 31} {y + 15} {cz + 15} minecraft:plains")

    # ---------------------------------------------------------------- /forceload
    if wants("land_forceload"):
        part = "land_forceload"
        for line in ("forceload query", "forceload add 0 0", "forceload query", "forceload add 0 0", "forceload query 15 15", "forceload query 16 15",
                     "forceload add -1 -1 20 20", "forceload query", "forceload add 40 5 30 -5", "forceload query", "forceload remove 0 0", "forceload remove 0 0",
                     "forceload remove -40 -40 40 40", "forceload query", "forceload add 0 0 255 256", "forceload add 0 0 255 255", "forceload remove all",
                     "forceload remove all", "forceload remove 0 0", "forceload add 30000000 0", "forceload add 0 -30000001", "forceload add 29999999 0", "forceload query",
                     "forceload remove all", "forceload add", "forceload add 1", "forceload add 1.5 1", "forceload add ^ ^", "forceload query a", "forceload remove",
                     "execute in minecraft:the_nether run forceload query", "execute in minecraft:the_nether run forceload add 5 5",
                     "execute in minecraft:the_nether run forceload remove all"):
            step(part, line)
        # One where nobody is goes on: a hopper hands what it has to the chest under it. (From when on is the disk's and the generator's
        # to say - the chunks about it have to be there, and the ticks of a step wait for none -, so it is waited for; how fast is not.)
        p.console("forceload add 1600 1600")
        step(part, "setblock 1600 -60 1600 chest")
        step(part, 'setblock 1600 -59 1600 hopper{Items:[{Slot:0b,id:"minecraft:stone",count:64}]}')

        def handed() -> int:
            said = json.dumps(p.said(a, "data get block 1600 -60 1600 Items[0].count"))
            found = [int(t) for t in re.findall(r'"text": "(\d+)"', said)]
            return found[0] if found else 0
        for _ in range(400):
            if handed():
                break
            p.run(1)
        first = handed()
        p.run(40)
        out[part].append(("a hopper of a chunk that is forced, forty ticks after its first", {"has handed on": handed() - first}))
        step(part, "setblock 1600 -60 1600 air")
        step(part, "setblock 1600 -59 1600 air")
        p.console("forceload remove all")

    # ---------------------------------------------------------------- /place
    if wants("land_place"):
        part = "land_place"
        step(part, f"place feature minecraft:void_start_platform {p.w(0, 5, 0)}")
        step(part, f"place feature bonus_chest {p.w(0, 0, 0)}")
        step(part, "place feature minecraft:nothing_like_it")
        # A fence beside the trunk reaches for it (TreeFeature.place: updateShapeAtEdge), whichever oak it is.
        put((3, 0, 2), "oak_fence")
        put((2, 0, 3), "oak_fence")
        step(part, f"place feature minecraft:oak {p.w(2, 0, 2)}", lambda: {"fences": [block((3, 0, 2)), block((2, 0, 3))], "trunk": block((2, 0, 2))}, 1)
        step(part, "place feature")
        step(part, "place feature minecraft:oak 29999000 0 0")
        step(part, f"place feature minecraft:oak {p.w(0, -80, 0)}")
        step(part, "place feature oak ~ ~")
        p.console(f"fill {p.w(-16, 0, -16)} {p.w(16, 29, 16)} air")
        step(part, "place structure minecraft:desert_pyramid 29999000 0 0")
        step(part, f"place structure minecraft:monument {p.w(0, 0, 0)}")
        step(part, f"place structure minecraft:no_such_house {p.w(0, 0, 0)}")
        step(part, "place structure #minecraft:village")
        step(part, "place structure")
        x0, _, z0 = p.at(0, 0, 0)
        corner = ((x0 >> 4) * 16 - x0, 0, (z0 >> 4) * 16 - z0)
        step(part, f"place structure minecraft:swamp_hut {p.w(0, 0, 0)}",
             lambda: {"made of": made_of(corner, (corner[0] + 15, 10, corner[2] + 15)), "witch": p.said(a, "data get entity @e[type=witch,limit=1] PersistenceRequired"),
                      "cat": p.said(a, "data get entity @e[type=cat,limit=1] PersistenceRequired")}, 1)      # (which cat it is, is drawn)
        p.console("kill @e[type=!player]")
        p.console(f"fill {p.w(*corner)} {p.w(corner[0] + 15, 10, corner[2] + 15)} air")
        for line in ("place jigsaw minecraft:village/plains/town_centers minecraft:no_name 1", "place jigsaw minecraft:no_pool minecraft:bottom 1",
                     "place jigsaw minecraft:village/plains/town_centers minecraft:bottom 0", "place jigsaw minecraft:village/plains/town_centers minecraft:bottom 21",
                     "place jigsaw minecraft:village/plains/town_centers minecraft:bottom", "place jigsaw minecraft:empty minecraft:bottom 3",
                     "place jigsaw minecraft:village/plains/town_centers"):
            step(part, line)
        # A pool of one element, no deeper than that: the same whichever way it is turned.
        step(part, f"place jigsaw minecraft:village/common/well_bottoms minecraft:bottom 1 {p.w(0, 10, 0)}", lambda: {"made of": made_of((-6, 0, -6), (6, 14, 6))}, 1)
        p.console("kill @e[type=!player]")
        p.console(f"fill {p.w(-8, 0, -8)} {p.w(8, 20, 8)} air")

    if wants("land_template"):
        part = "land_template"
        # (The soil a tree of land_place's stood on is dirt, until grass grows over it - which it does when chance has it, on the one
        # server and not on the other.)
        p.console(f"fill {p.w(-8, -1, -8)} {p.w(8, -1, 8)} grass_block")

        def template(line: str, lo: tuple, hi: tuple) -> None:
            step(part, line, lambda: {"there": row(lo, hi)}, 2)
            p.console("kill @e[type=!player]")
            p.console(f"fill {p.w(*lo)} {p.w(*hi)} air strict")
        far = lambda y: ((-8, y, -8), (8, y + 8, 8))
        for rotation in ("none", "clockwise_90", "180", "counterclockwise_90"):
            for mirror in ("none", "left_right", "front_back"):
                template(f"place template minecraft:igloo/top {p.w(0, 4, 0)} {rotation} {mirror}", *far(4))
        template(f"place template igloo/top {p.w(0, 4, 0)}", *far(4))
        template(f"place template igloo/top {p.w(0, 0, 0)}", (-2, -1, -2), (9, 5, 10))       # (on the grass, which is snowy under it)
        template(f"place template igloo/top {p.w(0, 4, 0)} none none 0.5 1234", *far(4))
        template(f"place template igloo/top {p.w(0, 4, 0)} 180 front_back 0.7 -99 strict", *far(4))
        template(f"place template igloo/top {p.w(0, 4, 0)} none none 1 5 strict", *far(4))
        template(f"place template village/plains/town_centers/plains_fountain_01 {p.w(0, 4, 0)}", *far(4))
        put((1, 4, 1), "water")
        template(f"place template village/plains/houses/plains_small_house_1 {p.w(0, 4, 0)} clockwise_90", *far(4))
        for line in ("place template no/such", "place template igloo/top 29999000 0 0", f"place template igloo/top {p.w(0, 0, 0)} 90",
                     f"place template igloo/top {p.w(0, 0, 0)} none both", f"place template igloo/top {p.w(0, 0, 0)} none none 2",
                     f"place template igloo/top {p.w(0, 0, 0)} none none -0.1", f"place template igloo/top {p.w(0, 0, 0)} none none 1 a",
                     f"place template igloo/top {p.w(0, 0, 0)} none none 1 1 loose", "place template UPPER", "place template"):
            step(part, line)

    # ---------------------------------------------------------------- /locate biome (a world of one biome: a worker's search is compared by hand)
    if wants("land_locate"):
        part = "land_locate"
        for line in ("locate biome plains", "locate biome minecraft:plains", "locate biome #minecraft:is_overworld", "locate biome desert", "locate biome #minecraft:is_ocean",
                     "locate biome nowhere", "locate biome #nowhere", "locate biome", "execute in minecraft:the_nether run locate biome desert"):
            said = p.said(a, line)
            out[part].append((line, {"said": [without_places(m) for m in said]}))

    # ---------------------------------------------------------------- /save-all, /save-off, /save-on
    if wants("land_save"):
        part = "land_save"
        for line in ("save-on", "save-off", "save-off", "save-all", "save-on", "save-on", "save-all flush", "save-all now", "save-all"):
            mark = len(a.chat)
            said = p.said(a, line)
            for _ in range(400):        # (what every dimension has to do is told some loops later)
                if not line.startswith("save-all") or line.endswith("now") or len(said) >= 2:
                    break
                p.sync()
                said = [m for m in a.said(mark) if m.get("translate") != "chat.type.admin"]
            name = line
            while name in {name for name, _ in out[part]}:
                name += " (again)"
            out[part].append((name, {"said": said}))
    return out


def without_places(v):
    """An answer without where it is about: the place is another in every run."""
    if isinstance(v, dict):
        if v.get("translate") == "chat.coordinates":
            return {"translate": v["translate"], "with": ["<x>", v["with"][1], "<z>"]}
        return {k: "<a place>" if k == "command" else without_places(x) for k, x in v.items()}
    return [without_places(x) for x in v] if isinstance(v, list) else v
