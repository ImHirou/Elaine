# SPDX-License-Identifier: GPL-3.0-or-later
"""What blocks say of who did something to them: `compare.py records_probe -k blocks`.

Each step is an act, and all that the statistics and the advancements of both players say behind it, so that what is counted too often is
seen as well. How long they have been here and how far they went is left out: that is no act of theirs."""
import math
import struct

import mcproto as mc

PARTS = {"blocks_menus", "blocks_clicked", "blocks_cauldron", "blocks_mined", "blocks_shot", "blocks_summoned", "blocks_entered",
         "blocks_brushed", "blocks_heard", "blocks_crafter"}

UP, NORTH, SOUTH = 1, 2, 3
START, ABORT, RELEASE = 0, 2, 6         # ServerboundPlayerActionPacket.Action
HERE = (0, 0, 0)                        # two blocks east of where both stand


def _uuid(name: str) -> str:
    return "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name)))


def record(p) -> dict:
    out: dict[str, list] = {}
    a, b = p.a, p.b
    begun = {id(c): {} for c in (a, b)}
    seq = iter(range(1, 100000))

    def of(client) -> dict:
        """What has been counted of it since it was asked last, and which advancements have come to have which criteria met."""
        counted = {k: v for k, v in client.ask_stats().items()
                   if not k.endswith(("_time", "_one_cm")) and "/minecraft:time_since_" not in k}
        met = {name: sorted(c for c, is_met in it["criteria"].items() if is_met) for name, it in client.advancements.items()}
        was, begun[id(client)] = begun[id(client)], met
        return {"counted": counted, "advancements": {name: got for name, got in met.items() if got and got != was.get(name)}}

    def step(part: str, name: str, **more) -> None:
        p.sync()
        out.setdefault(part, []).append((name, {"A": of(a), "B": of(b), **more}))

    def wants(part: str) -> bool:
        return not p.only or part in p.only

    def put(at: tuple, block: str) -> None:
        p.console(f"setblock {p.w(*at)} {block}")

    def hold(item: str | None, count: int = 1) -> None:
        a.send("set_carried_item", struct.pack(">h", 0))
        a.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(mc.ITEM[item] if item else 0, count if item else 0))
        p.sync()

    def given(line: str) -> None:
        """A survivor's hand holds this and its inventory nothing else."""
        p.console(f"clear {a.name}")
        if line:
            p.console(f"give {a.name} minecraft:{line}")
        a.send("set_carried_item", struct.pack(">h", 0))
        p.sync()

    def click(at: tuple = HERE, face: int = UP, cursor: tuple = (0.5, 1.0, 0.5)) -> None:
        a.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*p.at(*at)) + mc.varint(face) + struct.pack(">fff", *cursor) + b"\x00\x00" +
               mc.varint(next(seq)))
        p.sync()

    def dig(at: tuple = HERE, action: int = START) -> None:
        a.send("player_action", mc.varint(action) + mc.pack_block_pos(*p.at(*at)) + bytes([UP]) + mc.varint(next(seq)))
        p.sync()

    def shut() -> None:
        if a.window:
            a.send("container_close", mc.varint(a.window["id"]))
            a.window = None
            p.sync()

    def cleared() -> None:
        p.console(f"fill {p.w(-1, 0, -4)} {p.w(6, 5, 4)} air")
        p.console("kill @e[type=!player]")
        p.run(21)

    def mode(which: str) -> None:
        p.console(f"gamemode {which} {a.name}")
        p.sync()

    SOUTHERN, NORTHERN = dict(face=SOUTH, cursor=(0.5, 0.5, 1.0)), dict(face=NORTH, cursor=(0.5, 0.5, 0.0))

    if wants("blocks_menus"):
        p.console("kill @e[type=item]")         # (what another part's animals have left, a lead of theirs too, was picked up or not as it fell)
        p.sync()
        of(a), of(b)
        hold(None)
        book = 'lectern[has_book=true]{Book:{id:"minecraft:writable_book",count:1}}'
        kinds = ("crafting_table", "furnace", "smoker", "blast_furnace", "stonecutter", "loom", "grindstone", "smithing_table",
                 "cartography_table", "anvil", "brewing_stand", "beacon", "hopper", "dropper", "dispenser", "crafter", "barrel", "chest",
                 "copper_chest", "trapped_chest", "ender_chest", "red_shulker_box", "enchanting_table", book)
        for who in ("creative", "spectator"):
            mode(who)
            for kind in kinds:
                put(HERE, "air")
                put(HERE, kind)
                click()
                opened = bool(a.window)
                shut()
                step("blocks_menus", f"{kind.split('[')[0]}, {who}", opened=opened)
        mode("creative")
        for kind in ("chest", "barrel", "furnace", "hopper", "dispenser", "brewing_stand", "beacon", "red_shulker_box", "crafter"):
            put(HERE, "air")
            put(HERE, kind + '{lock:{items:"minecraft:stick"}}')
            click()
            opened = bool(a.window)
            shut()
            step("blocks_menus", f"{kind}, locked", opened=opened)
        put(HERE, "air")
        put(HERE, "chest")
        put((0, 1, 0), "stone")
        click(**NORTHERN)
        step("blocks_menus", "a chest under a stone", opened=bool(a.window))
        shut()
        put((0, 1, 0), "air")
        put(HERE, 'chest{LootTable:"minecraft:chests/simple_dungeon",LootTableSeed:5L}')
        click()
        shut()
        step("blocks_menus", "a chest with a table")
        put(HERE, "lectern")
        click()
        step("blocks_menus", "a lectern without a book", opened=bool(a.window))
        shut()
        cleared()

    if wants("blocks_clicked"):
        line = '["a","","",""]'
        sign = f"oak_sign{{front_text:{{messages:{line}}},back_text:{{messages:{line}}}}}"
        for name, block, item, how in (
                ("seeds into a composter", "composter", "kWheatSeeds", {}), ("...into one that is ready", "composter[level=8]", "kWheatSeeds", {}),
                ("a poppy into a pot", "flower_pot", "kPoppy", {}), ("...into a full one", "", "kPoppy", {}),
                ("a stick into a decorated pot", "decorated_pot", "kStick", {}), ("...a stone on top of it", "", "kStone", {}),
                ("a book into a shelf", "chiseled_bookshelf[facing=north]", "kBook", dict(face=NORTH, cursor=(0.9, 0.9, 0.0))),
                ("...and out of it", "", None, dict(face=NORTH, cursor=(0.9, 0.9, 0.0))),
                ("beef on a campfire", "campfire", "kBeef", {}), ("a candle on a cake", "cake", "kCandle", {}),
                ("...a bite of that", "", None, dict(face=NORTH, cursor=(0.5, 0.2, 0.0625))), ("...a candle on what is left", "", "kCandle", {}),
                ("shears on a pumpkin", "pumpkin", "kShears", SOUTHERN), ("shears on a full hive", "beehive[honey_level=5]", "kShears", SOUTHERN),
                ("a bottle on a full hive", "beehive[honey_level=5]", "kGlassBottle", SOUTHERN),
                ("shears on a hive that is not", "beehive[honey_level=4]", "kShears", SOUTHERN), ("a note block", "note_block", None, {}),
                ("a bell", "bell[attachment=floor,facing=north]", None, NORTHERN), ("...on its top", "", None, {}),
                ("glowstone on a respawn anchor", "respawn_anchor", "kGlowstone", {}), ("dye on a sign", sign, "kRedDye", SOUTHERN),
                ("honeycomb on it", "", "kHoneycomb", SOUTHERN), ("...and again", "", "kHoneycomb", SOUTHERN),
                ("flint and steel on TNT", "tnt", "kFlintAndSteel", {})):
            if block:
                put(HERE, "air")
                put(HERE, block)
            hold(item)
            click(**how)
            shut()
            step("blocks_clicked", name)
        cleared()
        hold(None)
        mode("survival")
        put(HERE, "note_block")
        dig()
        dig(action=ABORT)
        step("blocks_clicked", "a survivor begins to break a note block")
        mode("creative")
        cleared()

    if wants("blocks_cauldron"):
        mode("survival")
        for name, block, what in (
                ("water into a cauldron", "cauldron", "water_bucket"), ("...and out", "", "bucket"), ("lava into a cauldron", "cauldron", "lava_bucket"),
                ("...and out", "", "bucket"), ("powder snow into a cauldron", "cauldron", "powder_snow_bucket"), ("...and out", "", "bucket"),
                ("a bucket on two thirds", "water_cauldron[level=2]", "bucket"), ("a bottle filled", "", "glass_bottle"),
                ("...and poured back", "", None), ("...one of two", "", 'potion[potion_contents={potion:"minecraft:water"}] 2'),
                ("a bottle into an empty one", "cauldron", 'potion[potion_contents={potion:"minecraft:water"}]'),
                ("boots", "water_cauldron[level=3]", "leather_boots[dyed_color=255]"), ("...that are clean", "", None),
                ("a banner", "water_cauldron[level=3]", 'white_banner[banner_patterns=[{pattern:"minecraft:creeper",color:"red"}]]'),
                ("a shulker box", "water_cauldron[level=3]", "red_shulker_box")):
            if block:
                put(HERE, block)
            if what is not None:
                given(what)
            click()
            shut()
            step("blocks_cauldron", f"{name} ({block or 'the same'}, {what or 'the same'})")
        given("")
        mode("creative")
        hold("kWaterBucket")
        put(HERE, "cauldron")
        click()
        step("blocks_cauldron", "a creative player's bucket")
        cleared()

    if wants("blocks_mined"):
        p.console("gamerule block_drops false")
        p.console(f"attribute {a.name} minecraft:block_break_speed base set 1024")
        for who in ("creative", "survival"):
            for tool, blocks in (("wooden_pickaxe", ["stone"]), ("", ["stone"]), ("", ["dirt"]), ("shears", ["short_grass"]),
                                 ("", ["sunflower[half=lower]", "sunflower[half=upper]"]), ("", ["cake"]), ("", ["red_bed"]), ("", ["chest"]),
                                 ("iron_axe", ["bee_nest"]), ("wooden_pickaxe", ["infested_stone"]), ("wooden_pickaxe", ["ice"])):
                mode("creative")
                given(tool)
                mode(who)
                for dy, block in enumerate(blocks):
                    put((0, dy, 0), block)
                dig()
                step("blocks_mined", f"{blocks[0].split('[')[0]} with {tool or 'a hand'}, {who}")
                cleared()
        bee = '{entity_data:{id:"minecraft:bee"},min_ticks_in_hive:600,ticks_in_hive:0}'
        for n in (2, 3):
            given('iron_axe[enchantments={"minecraft:silk_touch":1}]')
            put(HERE, "bee_nest{bees:[" + ",".join([bee] * n) + "]}")
            dig()
            step("blocks_mined", f"a nest of {n} bees, by silk touch")
            cleared()
        given("")
        p.console(f"attribute {a.name} minecraft:block_break_speed base reset")
        p.console("gamerule block_drops true")
        mode("creative")

    if wants("blocks_shot"):
        for block in ("target", "bell[attachment=floor,facing=east]", "note_block"):
            for whose in ("", f",Owner:{_uuid(a.name)}", f",Owner:{_uuid(b.name)}"):
                put((4, 0, 0), block)
                x, y, z = p.at(4, 0, 0)
                p.console(f"summon arrow {x - 0.5} {y + 0.5} {z + 0.5} {{Motion:[1.0d,0.0d,0.0d]{whose}}}")
                p.run(2)
                step("blocks_shot", f"{block.split('[')[0]}, {'nobody' if not whose else 'A' if _uuid(a.name) in whose else 'B'}'s arrow")
                p.console("kill @e[type=arrow]")
                p.run(21)
        cleared()

    if wants("blocks_summoned"):
        # A stands four blocks from it, B twelve.
        x, y, z = p.at(-12, 0, 0)
        p.console(f"tp {b.name} {x + 0.5} {y} {z + 0.5}")
        p.sync()
        for name, blocks in (("snow golem", (((2, 0, 0), "snow_block"), ((2, 1, 0), "snow_block"), ((2, 2, 0), "carved_pumpkin"))),
                             ("iron golem", (((2, 0, 0), "iron_block"), ((2, 1, -1), "iron_block"), ((2, 1, 0), "iron_block"),
                                             ((2, 1, 1), "iron_block"), ((2, 2, 0), "carved_pumpkin")))):
            for at, block in blocks:
                put(at, block)
            step("blocks_summoned", name)
            cleared()
        for at, block in (((2, 0, 0), "soul_sand"), ((2, 1, -1), "soul_sand"), ((2, 1, 0), "soul_sand"), ((2, 1, 1), "soul_sand"),
                          ((2, 2, -1), "wither_skeleton_skull"), ((2, 2, 0), "wither_skeleton_skull")):
            put(at, block)
        hold("kWitherSkeletonSkull")
        click((2, 1, 1))
        step("blocks_summoned", "wither")
        cleared()
        hold(None)
        p.console(f"fill {p.w(1, 0, -1)} {p.w(3, 0, 1)} iron_block")
        put((2, 1, 0), "beacon")
        step("blocks_summoned", "a beacon that is put there")
        p.run(81)
        step("blocks_summoned", "...and shines")
        cleared()
        x, y, z = p.at(-2, 0, 0)
        p.console(f"tp {b.name} {x + 0.5} {y} {z + 0.5}")
        p.sync()

    if wants("blocks_entered"):
        for name, block in (("a cobweb", "cobweb"), ("water", "water"), ("a gateway", "end_gateway{Age:300L}")):
            for who in ("spectator", "creative"):
                mode(who)
                put((-2, 0, 0), block)
                p.run(3)
                for _ in range(5):
                    p.sync()
                step("blocks_entered", f"{name}, {who}")
                put((-2, 0, 0), "air")
                p.run(2)
        for which in ("red_bed", "straw_bed"):
            hold(None)
            put((0, 0, 0), f"{which}[facing=east,part=foot]")
            put((1, 0, 0), f"{which}[facing=east,part=head]")
            for hour in ("noon", "midnight"):
                p.console(f"time set {hour}")
                p.run(1)
                click()
                step("blocks_entered", f"{which}, {hour}")
                a.send("player_command", mc.varint(a.entity_id) + mc.varint(0) + mc.varint(0))       # STOP_SLEEPING
                p.sync()
            cleared()
        p.console("time set noon")

    if wants("blocks_brushed"):
        p.console(f"advancement grant {a.name} only minecraft:adventure/root")
        hold("kBrush")
        for name, block in (("a stack", 'suspicious_sand{item:{id:"minecraft:diamond",count:1}}'),
                            ("a table", 'suspicious_gravel{LootTable:"minecraft:archaeology/trail_ruins_common",LootTableSeed:7L}'),
                            ("a table without its namespace", 'suspicious_sand{LootTable:"archaeology/desert_well",LootTableSeed:7L}')):
            put(HERE, "air")
            put(HERE, block)
            a.send("move_player_rot", struct.pack(">ffB", -90.0, math.degrees(math.atan2(1.12, 1.5)), 1))
            click(face=4, cursor=(0.0, 0.5, 0.5))
            for _ in range(30):         # (a player's own ticks are the loops')
                p.sync()
            a.send("player_action", mc.varint(RELEASE) + mc.pack_block_pos(0, 0, 0) + b"\x00" + mc.varint(0))
            step("blocks_brushed", name)
        cleared()
        hold(None)

    if wants("blocks_heard"):
        def jumps(sneaks: bool) -> None:
            # Who jumped less than seven ticks ago has nothing to jump from: the server's own body of it is still up (stats.py, "stat_jumps":
            # on both servers so). How many ticks lie between two steps is drawn - it was seven or eight -, so it is let down first.
            for _ in range(8):
                p.sync()
            a.send("player_input", bytes([0x20 if sneaks else 0]))
            x, y, z = a.pos
            for dy in (1.0, 0.0):       # (once in a tick of its own a client says where it is, or it is thrown out)
                a.send("move_player_pos", struct.pack(">dddB", x, y + dy, z, dy == 0.0))
                a.tick_end()
            p.sync()

        put((4, 0, 0), "sculk_shrieker")
        jumps(True)
        step("blocks_heard", "sneaking, by a shrieker")
        put((2, 0, 0), "sculk_sensor")
        jumps(False)
        p.run(1)
        jumps(True)
        step("blocks_heard", "sneaking, by a sensor that something is on its way to")
        p.run(60)
        jumps(True)
        step("blocks_heard", "sneaking, by a sensor")
        a.send("player_input", bytes([0]))
        cleared()
        # What dies beside a catalyst: by nobody's hand, by hers. (What it drops is drawn, and so is who takes it up.)
        p.console("gamerule mob_drops false")
        put((3, 0, 0), "sculk_catalyst")
        for by_hand in (False, True):
            x, y, z = p.at(0, 0, 0)
            p.console(f'summon pig {x + 0.5} {y} {z + 0.5} {{Health:1f,attributes:[{{id:"minecraft:movement_speed",base:0d}}]}}')
            p.run(1)
            pig = next(i for i, e in a.entities.items() if e.type == mc.ENTITY_TYPE["kPig"])
            if by_hand:
                a.send_together(("attack", mc.varint(pig)), ("punch",))
            else:
                p.console("kill @e[type=pig]")
            p.run(22)
            step("blocks_heard", f"a pig beside a catalyst, {'by hand' if by_hand else 'by command'}")
        p.console("gamerule mob_drops true")
        cleared()

    if wants("blocks_crafter"):
        whole = ["iron_ingot"] * 4 + ["crafting_table", "iron_ingot", "redstone", "dropper", "redstone"]
        for name, grid, into in (("planks", ["oak_log"], ""), ("a crafter, into a chest", whole, "chest"), ("a crafter", whole, "")):
            for at in ((0, 1, 0), HERE, (1, 0, 0)):
                put(at, "air")
            if into:
                put((1, 0, 0), into)
            items = ",".join(f'{{Slot:{i}b,id:"minecraft:{item}",count:1}}' for i, item in enumerate(grid))
            put(HERE, f"crafter[orientation=east_up]{{Items:[{items}]}}")
            put((0, 1, 0), "redstone_block")
            p.run(6)
            step("blocks_crafter", name)
        cleared()
    return out
