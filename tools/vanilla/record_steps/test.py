# SPDX-License-Identifier: GPL-3.0-or-later
"""Structures in and out of the world: a structure block, by its screen and by a signal, a jigsaw block's button, a test instance
block's screen (server/structures.cpp, server/blocks/game_master.cpp, server/tests/instance.cpp) - what is said, and what is there
behind it. `compare.py records_probe -k test_`.

What is saved stays in the world's folder, on both servers: every name here is saved before it is loaded."""
import struct

import mcproto as mc

PARTS = {"test_save_load", "test_hung", "test_signal", "test_refused", "test_jigsaw", "test_instance"}

SAVE, LOAD, CORNER, DATA = range(4)
UPDATE, SAVE_AREA, LOAD_AREA, SCAN_AREA = range(4)
TURNS = ("none", "clockwise_90", "180", "counterclockwise_90")
MIRRORS = ("none", "left_right", "front_back")


def record(p) -> dict:
    out: dict[str, list] = {part: p.steps(part) for part in PARTS}
    a = p.a

    def wants(part: str) -> bool:
        return not p.only or part in p.only

    told_of: dict = {}
    read = [0]

    def block(at: tuple):
        """The state A is shown there: what it was last told of it, else its chunk's."""
        for name, data in a.log[read[0]:]:
            if name == "block_update":
                pos, state = mc.parse_block_update(mc.Reader(bytes.fromhex(data)))
                told_of[pos] = state
            elif name == "section_blocks_update":
                told_of.update(mc.parse_section_blocks_update(mc.Reader(bytes.fromhex(data))))
        read[0] = len(a.log)
        pos = p.at(*at)
        return told_of[pos] if pos in told_of else a.block_at(pos)

    def row(lo: tuple, hi: tuple) -> list:
        return [block((x, y, z)) for y in range(lo[1], hi[1] + 1) for z in range(lo[2], hi[2] + 1) for x in range(lo[0], hi[0] + 1)]

    def data(at: tuple, path: str = "") -> list:
        return p.said(a, f"data get block {p.w(*at)} {path}".rstrip())

    def sent(name: str, body: bytes, waits: bool = False) -> list:
        """What A is told of a packet; `waits`: until there is something (here a structure is saved by a worker)."""
        mark = len(a.chat)
        a.send(name, body)
        for _ in range(200 if waits else 3):
            p.sync()
            if waits and a.said(mark):
                break
        return a.said(mark)

    def screen(at: tuple, update: int, mode: int, name: str, offset: tuple = (0, 1, 0), size: tuple = (0, 0, 0), mirror: int = 0, rotation: int = 0,
               integrity: float = 1.0, seed: int = 0, flags: int = 4) -> list:
        return sent("set_structure_block", mc.pack_block_pos(*p.at(*at)) + mc.varint(update) + mc.varint(mode) + mc.mc_str(name) +
                    struct.pack(">6b", *offset, *size) + mc.varint(mirror) + mc.varint(rotation) + mc.mc_str("") + struct.pack(">f", integrity) +
                    mc.varint(seed) + bytes([flags]), waits=update != UPDATE)

    def put(at: tuple, what: str) -> None:
        p.console(f"setblock {p.w(*at)} {what}")

    def cleared(lo: tuple, hi: tuple) -> None:
        p.console("kill @e[type=!player]")
        p.console(f"fill {p.w(*lo)} {p.w(*hi)} air strict")

    def who(at: tuple, kind: str, path: str) -> list:
        """What an entity of that kind that stands about there says of itself."""
        x, y, z = p.at(*at)
        return p.said(a, f"data get entity @e[type={kind},x={x},y={y},z={z},distance=..1.5,limit=1,sort=nearest] {path}")

    # ---------------------------------------------------------------- saved, and loaded every way about
    if wants("test_save_load"):
        steps = out["test_save_load"]
        for x in range(3):
            for z in range(2):
                put((x, 0, z), "stone")
        put((0, 1, 0), "oak_stairs[facing=east]")
        put((1, 1, 0), 'chest[facing=west]{CustomName:"Hoard",Items:[{Slot:3b,id:"minecraft:diamond",count:5}]}')
        put((2, 1, 0), "oak_fence")
        put((0, 1, 1), "structure_void")
        put((1, 1, 1), 'oak_sign[rotation=3]{front_text:{messages:["a","b","",""]}}')
        put((2, 1, 1), "oak_slab[waterlogged=true]")
        put((0, 0, -2), "structure_block[mode=save]")
        p.console(f"summon armor_stand {p.w(0, 1, 1)} {{Rotation:[30f,0f],NoGravity:1b,ShowArms:1b}}")
        steps.append(("saved", {"said": screen((0, 0, -2), SAVE_AREA, SAVE, "probe/house", (0, 0, 2), (3, 2, 2)), "block": data((0, 0, -2))}))
        cleared((0, 0, 0), (2, 1, 1))
        put((0, 5, 0), "structure_block")
        for r, rotation in enumerate(TURNS):
            for m, mirror in enumerate(MIRRORS):
                first = screen((0, 5, 0), LOAD_AREA, LOAD, "probe/house", (0, 1, 0), (0, 0, 0), m, r)
                said = screen((0, 5, 0), LOAD_AREA, LOAD, "probe/house", (0, 1, 0), (3, 2, 2), m, r)
                p.run(2)
                stands = {path: p.said(a, f"data get entity @e[type=armor_stand,limit=1] {path}") for path in ("Pos", "Rotation", "ShowArms")}
                steps.append((f"turned {rotation}, mirrored {mirror}", {"first": first, "said": said, "there": row((-3, 6, -3), (3, 7, 3)), "stands": stands}))
                cleared((-3, 6, -3), (3, 8, 3))
        steps.append(("...what the block says", {"block": data((0, 5, 0))}))
        for integrity, seed, flags in ((0.5, 1234, 4), (0.5, 99, 4 | 8), (1.0, 7, 1 | 8), (0.0, 3, 1)):
            said = screen((0, 5, 0), LOAD_AREA, LOAD, "probe/house", (0, 1, 0), (3, 2, 2), 0, 0, integrity, seed, flags)
            p.run(2)
            steps.append((f"integrity {integrity}, seed {seed}, flags {flags}",
                          {"said": said, "there": row((0, 6, 0), (2, 7, 1)), "stands": p.said(a, "data get entity @e[type=armor_stand,limit=1] ShowArms")}))
            cleared((-3, 6, -3), (3, 8, 3))
        put((0, 5, 0), "air")
        put((0, 0, -2), "air")

    # ---------------------------------------------------------------- what hangs on a wall
    if wants("test_hung"):
        steps = out["test_hung"]
        for x in range(3):
            for y in range(3):
                put((x, y, 1), "stone")
        p.console(f"summon item_frame {p.w(0, 0, 0)} {{Facing:2b,ItemRotation:3b,Item:{{id:\"minecraft:apple\",count:1}}}}")
        p.console(f"summon item_frame {p.w(1, 0, 2)} {{Facing:3b}}")
        p.console(f"summon item_frame {p.w(2, 3, 1)} {{Facing:1b}}")
        p.console(f"summon painting {p.w(0, 1, 0)} {{facing:2b,variant:\"minecraft:kebab\"}}")
        p.console(f"summon painting {p.w(1, 1, 0)} {{facing:2b,variant:\"minecraft:pool\"}}")
        p.console(f"summon painting {p.w(1, 1, 2)} {{facing:0b,variant:\"minecraft:pool\"}}")
        put((0, 0, -2), "structure_block[mode=save]")
        steps.append(("saved", {"said": screen((0, 0, -2), SAVE_AREA, SAVE, "probe/wall", (0, 0, 2), (3, 4, 3))}))
        cleared((0, 0, 0), (2, 3, 2))
        put((0, 5, 0), "structure_block")

        def hung() -> dict:
            """Each that hangs there, by its kind and its picture."""
            facts = {}
            for kind, tag in (("item_frame", "{ItemRotation:3b}"), ("item_frame", "{Facing:1b}"), ("item_frame", "{ItemRotation:0b}"),
                              ("painting", '{variant:"minecraft:kebab"}')):
                for path in ("Pos", "block_pos", "Rotation", "Facing" if kind == "item_frame" else "facing"):
                    facts[f"{kind}{tag} {path}"] = p.said(a, f"data get entity @e[type={kind},limit=1,sort=nearest,nbt={tag}] {path}")
            facts["pools"] = [p.said(a, f'data get entity @e[type=painting,limit=1,sort={how},nbt={{variant:"minecraft:pool"}}] block_pos') for how in ("nearest", "furthest")]
            return facts
        for r, rotation in enumerate(TURNS):
            for m, mirror in enumerate(MIRRORS):
                screen((0, 5, 0), LOAD_AREA, LOAD, "probe/wall", (0, 1, 0), (3, 4, 3), m, r)
                steps.append((f"turned {rotation}, mirrored {mirror}", hung()))
                cleared((-3, 6, -3), (3, 10, 3))
        put((0, 5, 0), "air")
        put((0, 0, -2), "air")

    # ---------------------------------------------------------------- by a signal
    if wants("test_signal"):
        steps = out["test_signal"]
        put((0, 0, 2), "gold_block")
        put((0, 0, 0), 'structure_block[mode=save]{mode:"SAVE",name:"probe/nugget",posX:0,posY:0,posZ:2,sizeX:1,sizeY:1,sizeZ:1}')
        put((1, 0, 0), "redstone_block")
        steps.append(("one that saves", {"block": data((0, 0, 0))}))
        put((4, 0, 0), 'structure_block[mode=load]{mode:"LOAD",name:"probe/nugget",posX:0,posY:0,posZ:2}')
        put((5, 0, 0), "redstone_block")
        steps.append(("one that loads", {"block": data((4, 0, 0)), "there": block((4, 0, 2))}))
        put((4, 0, 2), "air")
        put((3, 0, 0), "redstone_block")
        steps.append(("...powered once more", {"there": block((4, 0, 2))}))
        put((3, 0, 0), "air")
        put((5, 0, 0), "air")
        steps.append(("...powered no more", {"block": data((4, 0, 0), "powered")}))
        put((8, 0, 0), 'structure_block[mode=corner]{mode:"CORNER",name:"probe/nugget"}')
        put((9, 0, 0), "redstone_block")
        put((5, 0, 0), "redstone_block")
        steps.append(("one that forgets, and the other once more", {"there": block((4, 0, 2)), "size": data((4, 0, 0), "sizeX")}))
        cleared((0, 0, 0), (9, 0, 2))

    # ---------------------------------------------------------------- what cannot be
    if wants("test_refused"):
        steps = out["test_refused"]
        put((0, 0, 0), "structure_block")
        put((0, 0, 2), "stone")
        for what, args in (("nothing of that name", (LOAD_AREA, LOAD, "probe/not/there")), ("no way out", (LOAD_AREA, LOAD, "../../x")),
                           ("loaded in save mode", (LOAD_AREA, SAVE, "igloo/top")), ("the jar's own", (LOAD_AREA, LOAD, "igloo/top")),
                           ("saved in load mode", (SAVE_AREA, LOAD, "probe/it", (0, 0, 2), (1, 1, 1))), ("a device's name", (SAVE_AREA, SAVE, "con", (0, 0, 2), (1, 1, 1))),
                           ("a way out", (SAVE_AREA, SAVE, "a/../b", (0, 0, 2), (1, 1, 1))), ("no name", (SAVE_AREA, SAVE, "", (0, 0, 2), (1, 1, 1))),
                           ("no identifier", (SAVE_AREA, SAVE, "Upper Case", (0, 0, 2), (1, 1, 1))), ("no corners", (SCAN_AREA, SAVE, "probe/it")),
                           ("nothing at all", (SAVE_AREA, SAVE, "probe/empty")), ("...which is loaded", (LOAD_AREA, LOAD, "probe/empty")),
                           ("a corner's", (SAVE_AREA, CORNER, "probe/it"))):
            steps.append((what, {"said": screen((0, 0, 0), *args), "name": data((0, 0, 0), "name"), "author": data((0, 0, 0), "author"), "state": block((0, 0, 0))}))
        cleared((0, 0, 0), (0, 0, 2))

    # ---------------------------------------------------------------- a jigsaw block's button
    if wants("test_jigsaw"):
        steps = out["test_jigsaw"]

        def press(name: str, state: str, tag: str, levels: int, keep: bool) -> None:
            put((0, 6, 0), f"jigsaw[orientation={state}]{{{tag}}}")
            sent("jigsaw_generate", mc.pack_block_pos(*p.at(0, 6, 0)) + mc.varint(levels) + bytes([keep]))
            p.run(2)
            there = row((-6, 0, -6), (6, 20, 6))
            jigsaws = [i for i, s in enumerate(there) if mc.BLOCK["kJigsaw"] - 10 <= s <= mc.BLOCK["kJigsaw"] + 1]
            steps.append((name, {"how many": len([s for s in there if s]), "jigsaws": len(jigsaws)}))
            cleared((-7, 0, -7), (7, 20, 7))
        well = 'pool:"minecraft:village/common/well_bottoms",target:"minecraft:bottom"'
        press("the bottom of a well, over it", "up_north", well, 1, False)
        press("...its jigsaws kept", "up_north", well, 1, True)
        press("...no level", "up_north", well, 0, True)
        press("...under it", "down_south", well, 1, False)
        press("...beside it", "east_up", well, 1, False)
        press("no such jigsaw", "up_north", 'pool:"minecraft:village/common/well_bottoms",target:"minecraft:top_hat"', 1, False)
        press("no such pool", "up_north", 'pool:"minecraft:no/such",target:"minecraft:bottom"', 1, False)
        press("the empty pool", "up_north", "", 1, False)

    # ---------------------------------------------------------------- a test instance block's screen
    if wants("test_instance"):
        steps = out["test_instance"]
        INIT, QUERY, SET, RESET, SAVE_TEST, EXPORT, RUN = range(7)
        put((0, 0, 0), "test_instance_block")

        def press(action: int, name, size: tuple = (3, 2, 3), rotation: int = 0, waits: int = 2) -> dict:
            said = sent("test_instance_block_action", mc.pack_block_pos(*p.at(0, 0, 0)) + mc.varint(action) +
                        (b"\x01" + mc.mc_str(name) if name else b"\x00") + b"".join(mc.varint(v) for v in size) + mc.varint(rotation) + b"\x00" + mc.varint(0) + b"\x00")
            p.run(waits)
            return {"said": said, "block": data((0, 0, 0)), "there": row((-1, 0, 0), (4, 4, 5))}
        pass_ = "minecraft:always_pass"
        for at in ((1, 1, 2), (-1, 1, 1), (1, 3, 1), (3, 2, 2), (4, 1, 1), (1, 0, 3)):
            put(at, "barrier")
        put((1, 2, 2), "stone")
        put((0, 1, 1), "water")
        p.console(f"summon pig {p.w(1, 1, 2)} {{NoAI:1b}}")
        steps.append(("reset", {**press(RESET, pass_), "pig": p.said(a, "data get entity @e[type=pig,limit=1] NoAI")}))
        steps.append(("reset, a test there is not", press(RESET, "minecraft:not_there")))
        steps.append(("reset, no test", press(RESET, None)))
        steps.append(("saved, no test", press(SAVE_TEST, None)))
        steps.append(("exported, no test", press(EXPORT, None)))
        steps.append(("run, a test there is not", press(RUN, "minecraft:not_there")))
        put((0, 1, 1), "emerald_block")
        put((2, 2, 1), "oak_stairs[facing=east]")
        steps.append(("saved by the name of a test there is not", press(SAVE_TEST, "probe:room")))
        for rotation in range(4):
            steps.append((f"set, turned {rotation}", press(SET, pass_, (2, 3, 1), rotation)))
        cleared((-1, 0, 0), (4, 4, 5))
        p.console("forceload remove all")
    return out
