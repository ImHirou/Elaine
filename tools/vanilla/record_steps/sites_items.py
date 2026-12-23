# SPDX-License-Identifier: GPL-3.0-or-later
"""What items and menus say of who uses them: which statistics of an item a use, a craft, a throw and a pick-up count, and which
advancements that hang on an item are made. (docs/conventions/records.md, "What items and menus say")"""
import struct

import mcproto as mc

PARTS = {"items_used", "items_worn", "items_made", "items_thrown", "items_told"}

KINDS = ("used/", "crafted/", "broken/", "picked_up/", "dropped/")
OWN = {"custom/minecraft:drop", "custom/minecraft:play_record", "custom/minecraft:enchant_item"}
PICKUP, QUICK_MOVE, SWAP, THROW = 0, 1, 2, 4            # ContainerInput
OUTSIDE = -999
DROP_ALL, DROP_ONE, RELEASE = 4, 5, 6                   # ServerboundPlayerActionPacket.Action


class Hands:
    """What p.a does with an item, and what is counted of it."""

    def __init__(self, p):
        self.p, self.c, self.seq = p, p.a, 5000
        self.c.ask_stats()

    def give(self, item: str | None, count: int = 1, slot: int = 36, components: dict | None = None) -> None:
        stack = mc.item_stack(mc.ITEM[item], count, components or {}) if item else mc.item_stack(0, 0)
        self.c.send("set_creative_mode_slot", struct.pack(">h", slot) + stack)
        self.c.send("set_carried_item", struct.pack(">h", 0))

    def point(self, pos: tuple, face: int = 1) -> None:
        self.seq += 1
        self.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*pos) + mc.varint(face) + struct.pack(">fff", 0.5, 1.0, 0.5) +
                    b"\x00\x00" + mc.varint(self.seq))

    def use(self, yaw: float = 0.0, pitch: float = 0.0) -> None:
        self.seq += 1
        self.c.send("use_item", mc.varint(0) + mc.varint(self.seq) + struct.pack(">ff", yaw, pitch))

    def action(self, kind: int, pos: tuple = (0, 0, 0)) -> None:
        self.seq += 1
        self.c.send("player_action", mc.varint(kind) + mc.pack_block_pos(*pos) + b"\x00" + mc.varint(self.seq))

    def click(self, slot: int, button: int, kind: int) -> None:
        """A click on the menu that is open, of a client that foresees nothing: the server says what came of it."""
        self.p.sync()
        c = self.c
        c.send("container_click", mc.varint(c.window["id"] if c.window else 0) + mc.varint(c.state_id) + struct.pack(">hb", slot, button) +
               mc.varint(kind) + mc.varint(0) + mc.hashed_stack(None))

    def close(self) -> None:
        self.p.sync()
        if self.c.window:
            self.c.send("container_close", mc.varint(self.c.window["id"]))
            self.c.window = self.c.cursor = None

    def loops(self, n: int) -> None:
        for _ in range(n):
            self.p.lock.mark()

    def counted(self) -> dict:
        self.p.sync()
        return {"counted": {k: n for k, n in self.c.ask_stats().items() if k.startswith(KINDS) or k in OWN}}

    def made(self, *names: str) -> dict:
        self.p.sync()
        has = self.c.advancements
        return {name: f"minecraft:{name}" in has and self.c.advancement_done(f"minecraft:{name}") for name in names}


def items_used(p, h: Hands) -> list:
    out = []
    ground = p.at(2, -1, 0)
    for name, item, act in (
            ("a stone is placed", "kStone", lambda: h.point(ground)),
            ("...where one stands", "kStone", lambda: h.point(ground)),
            ("a stick on the ground", "kStick", lambda: h.point(p.at(1, -1, 2))),
            ("flint and steel on the ground", "kFlintAndSteel", lambda: h.point(p.at(-2, -1, 3))),
            ("a painting where it has no room", "kPainting", lambda: h.point(p.at(1, -1, 2), 2)),
            ("a spawn egg", "kPigSpawnEgg", lambda: h.point(p.at(2, -1, 3))),
            ("a snowball", "kSnowball", lambda: h.use(0.0, -60.0)),
            ("an ender pearl", "kEnderPearl", lambda: h.use(0.0, -60.0)),
            ("a rocket, on no wings", "kFireworkRocket", lambda: h.use(0.0, -60.0)),
            ("a book and quill", "kWritableBook", h.use),
            ("an empty map", "kMap", h.use),
            ("a spyglass", "kSpyglass", h.use),
            ("a goat horn", "kGoatHorn", h.use),
            ("a shield that is held up", "kShield", h.use),
            ("a carrot on a stick, by foot", "kCarrotOnAStick", h.use),
            ("a helmet", "kDiamondHelmet", h.use),
            ("...the same again", "kDiamondHelmet", h.use),
            ("a glass bottle at nothing", "kGlassBottle", lambda: h.use(0.0, -90.0)),
            ("a bucket of water into the sky", "kWaterBucket", lambda: h.use(0.0, -90.0)),
            ("a bucket of water at the feet", "kWaterBucket", lambda: h.use(0.0, 90.0)),
            ("a glass bottle at that water", "kGlassBottle", lambda: h.use(0.0, 90.0)),
            ("a bucket at that water", "kBucket", lambda: h.use(0.0, 90.0))):
        h.give(item)
        act()
        out.append((name, h.counted()))
        h.action(RELEASE)
    h.give("kFishingRod")
    h.use()
    out.append(("a fishing rod is cast", h.counted()))
    h.use()
    out.append(("...and drawn in", h.counted()))
    p.console(f"setblock {p.w(2, 0, -2)} jukebox")
    h.give("kMusicDisc13")
    h.point(p.at(2, 0, -2))
    out.append(("a disc into a jukebox", h.counted()))
    h.give("kStick")
    h.point(p.at(2, 0, -2))
    out.append(("...and out of it", h.counted()))
    p.console(f"setblock {p.w(2, 0, -2)} air")
    h.give(None)
    p.console("kill @e[type=!player]")
    p.run(25)
    return out


def items_worn(p, h: Hands) -> list:
    out = []
    at = p.at(1, 0, 2)
    p.console(f"gamemode survival {p.a.name}")
    for item in ("iron_pickaxe", "stick", "shears"):
        p.console(f"setblock {'%d %d %d' % at} torch")
        p.console(f"item replace entity {p.a.name} weapon.mainhand with minecraft:{item}")
        h.action(0, at)             # START_DESTROY_BLOCK: a torch is gone at once
        out.append((f"a torch is mined with {item}", h.counted()))
    p.console(f"item replace entity {p.a.name} weapon.mainhand with minecraft:flint_and_steel[damage=63]")
    h.point(p.at(-2, -1, -3))
    out.append(("flint and steel, for the last time", h.counted()))
    p.console(f"item replace entity {p.a.name} weapon.mainhand with minecraft:golden_apple 2")
    h.use()
    h.loops(8)
    h.action(RELEASE)
    h.loops(8)
    out.append(("a golden apple is bitten into", h.counted()))
    h.use()
    h.loops(45)
    out.append(("...and eaten", h.counted()))
    p.console(f"gamemode creative {p.a.name}")
    h.give(None)
    p.console("kill @e[type=!player]")
    p.run(2)
    return out


def items_made(p, h: Hands) -> list:
    out = []
    h.give("kOakLog", 12)
    h.click(36, 0, PICKUP)
    h.click(1, 0, PICKUP)
    out.append(("logs in the grid", h.counted()))
    for name, put_down, (button, kind) in (("the left button on four planks", 9, (0, PICKUP)), ("the right button", 10, (1, PICKUP)),
                                           ("the drop key", None, (0, THROW)), ("...for all of it", None, (1, THROW)),
                                           ("a number key", None, (4, SWAP)), ("a shift-click", None, (0, QUICK_MOVE))):
        h.click(0, button, kind)
        out.append((name, h.counted()))
        if put_down:
            h.click(put_down, 0, PICKUP)

    def station(block: str) -> None:
        p.console(f"setblock {p.w(2, 0, 2)} {block}")
        h.give(None)
        p.sync()
        h.point(p.at(2, 0, 2))
        p.sync()

    station('furnace{Items:[{Slot:2b,id:"minecraft:iron_ingot",count:12}]}')
    for name, (button, kind) in (("a furnace: the right button on twelve", (1, PICKUP)), ("a furnace: the drop key", (0, THROW)),
                                 ("a furnace: a number key", (5, SWAP))):
        h.click(2, button, kind)
        out.append((name, h.counted()))
        h.click(3, 0, PICKUP)
    h.close()
    station('furnace{Items:[{Slot:2b,id:"minecraft:gold_ingot",count:7}]}')
    h.click(2, 0, QUICK_MOVE)
    out.append(("a furnace: a shift-click", h.counted()))
    h.close()
    station("stonecutter")
    h.give("kStone", 4, 37)
    for name, kind in (("a stonecutter: the left button", PICKUP), ("a stonecutter: a shift-click", QUICK_MOVE)):
        h.click(30, 0, QUICK_MOVE)
        p.sync()
        h.c.send("container_button_click", mc.varint(h.c.window["id"]) + mc.varint(0))
        h.click(1, 0, kind)
        out.append((name, h.counted()))
        h.click(3, 0, PICKUP)
    h.close()
    for slot in range(9, 45):
        h.give(None, slot=slot)
    p.console(f"setblock {p.w(2, 0, 2)} air")
    p.console("kill @e[type=!player]")
    p.run(2)
    return out


def items_thrown(p, h: Hands) -> list:
    out = []
    h.give("kCobblestone", 6)
    for name, kind in (("one is thrown", DROP_ONE), ("all are", DROP_ALL), ("an empty hand", DROP_ALL)):
        h.action(kind)
        out.append((name, h.counted()))
    h.give("kApple", 5)
    h.click(36, 0, PICKUP)
    h.click(OUTSIDE, 1, PICKUP)
    out.append(("one is let fall out of the menu", h.counted()))
    h.click(OUTSIDE, 0, PICKUP)
    out.append(("...and the rest", h.counted()))
    h.give("kEgg", 3, -1)
    out.append(("three are thrown out of the creative screen", h.counted()))
    p.console("kill @e[type=!player]")
    h.give("kCobblestone", 62)
    for slot in range(9, 45):
        if slot != 36:
            h.give("kDiamondSword", slot=slot)
    p.console(f"gamemode survival {p.a.name}")
    p.console(f'execute at {p.a.name} run summon item ~ ~ ~ {{Item:{{id:"minecraft:cobblestone",count:5}},PickupDelay:0s}}')
    p.run(3)
    out.append(("five lie there, of which two have room", h.counted()))
    p.console(f"clear {p.a.name} diamond_sword 1")
    p.run(3)
    out.append(("...and the three that are left, once there is a slot", h.counted()))
    p.console(f"gamemode creative {p.a.name}")
    p.console("kill @e[type=!player]")
    for slot in range(9, 45):
        h.give(None, slot=slot)
    p.run(2)
    return out


def items_told(p, h: Hands) -> list:
    out = []
    copper, soil = p.at(2, 0, -3), p.at(2, -1, 3)
    WAX, PLANT, BETSY = ("husbandry/wax_on", "husbandry/wax_off"), "husbandry/plant_seed", "adventure/ol_betsy"
    LOOT, BREW, ENCHANT = "nether/loot_bastion", "nether/brew_potion", "story/enchant_item"
    p.console(f"setblock {'%d %d %d' % copper} copper_block")
    for name, item in (("an axe on copper", "kIronAxe"), ("honeycomb on copper", "kHoneycomb"), ("honeycomb on waxed copper", "kHoneycomb"),
                       ("an axe on waxed copper", "kIronAxe")):
        h.give(item)
        h.point(copper)
        out.append((name, {**h.counted(), **h.made(*WAX)}))
    h.give("kWheatSeeds")
    h.point(soil)
    out.append(("seeds on grass", {**h.counted(), **h.made(PLANT)}))
    p.console(f"setblock {'%d %d %d' % soil} farmland[moisture=7]")
    h.point(soil)
    out.append(("seeds on farmland", {**h.counted(), **h.made(PLANT)}))
    p.console(f'item replace entity {p.a.name} weapon.mainhand with minecraft:crossbow[charged_projectiles=[{{id:"minecraft:arrow"}}]]')
    out.append(("a loaded crossbow in the hand", h.made(BETSY)))
    h.use(0.0, -60.0)
    out.append(("...that shoots", {**h.counted(), **h.made(BETSY)}))

    box = p.at(2, 0, 0)
    table = 'LootTable:"minecraft:chests/bastion_other"'

    def put(block: str) -> None:
        h.close()
        p.console(f"setblock {'%d %d %d' % box} air")
        p.console(f"setblock {'%d %d %d' % box} {block}")
        h.give(None)
    put(f"chest{{{table}}}")
    p.console(f"gamemode spectator {p.a.name}")
    h.point(box)
    out.append(("a spectator clicks a chest nobody has opened", h.made(LOOT)))
    p.console(f"gamemode creative {p.a.name}")
    h.point(box)
    out.append(("...and one who is none", h.made(LOOT)))
    put("brewing_stand{Items:[{Slot:0b,id:\"minecraft:potion\",count:1,components:{\"minecraft:potion_contents\":{potion:\"minecraft:swiftness\"}}},"
        "{Slot:4b,id:\"minecraft:blaze_powder\",count:1}]}")
    h.point(box)
    h.click(4, 0, QUICK_MOVE)
    out.append(("fuel is taken out of a brewing stand", h.made(BREW)))
    h.click(0, 0, QUICK_MOVE)
    out.append(("...and a potion", h.made(BREW)))
    put("enchanting_table")
    h.give("kLapisLazuli", 5, 37)
    h.give("kDiamondSword")
    h.point(box)
    p.sync()
    offer = lambda: h.c.send("container_button_click", mc.varint(h.c.window["id"]) + mc.varint(0))      # noqa: E731
    offer()
    out.append(("an offer of an empty enchanting table", {**h.counted(), **h.made(ENCHANT)}))
    h.click(29, 0, QUICK_MOVE)
    h.click(30, 0, QUICK_MOVE)
    p.sync()
    offer()
    out.append(("...and of one with a sword", {**h.counted(), **h.made(ENCHANT)}))

    # Which of a block's two hooks took the click: useItemOn is told as ITEM_USED_ON_BLOCK, useWithoutItem is not.
    ANCHOR, HONEY, GLOWS = "nether/charge_respawn_anchor", "husbandry/safely_harvest_honey", "husbandry/make_a_sign_glow"
    put("respawn_anchor[charges=2]")
    for name in ("glowstone into an anchor of two charges", "...and once more"):
        h.give("kGlowstone")
        h.point(box)
        out.append((name, h.made(ANCHOR)))
    p.console(f"setblock {p.w(2, -1, 0)} campfire")
    for name, honey in (("a bottle at a hive that is not full, over a fire", 4), ("...and at one that is", 5)):
        put(f"beehive[honey_level={honey}]")
        h.give("kGlassBottle")
        h.point(box)
        out.append((name, h.made(HONEY)))
    for name, glows in (("glow ink on a sign that glows", 1), ("...and on one that does not", 0)):
        text = '{messages:["a","","",""],has_glowing_text:%db}' % glows
        put(f"oak_sign[rotation=4]{{front_text:{text},back_text:{text}}}")
        h.give("kGlowInkSac")
        h.point(box)
        out.append((name, h.made(GLOWS)))
    put("air")
    p.console(f"setblock {p.w(2, -1, 0)} grass_block")
    for slot in range(9, 45):
        h.give(None, slot=slot)
    p.console("kill @e[type=!player]")
    p.run(2)
    return out


def record(p) -> dict:
    p.console("gamerule minecraft:show_advancement_messages false")
    h = Hands(p)
    out = {}
    for part in (items_used, items_worn, items_made, items_thrown, items_told):
        if not p.only or part.__name__ in p.only:
            out[part.__name__] = part(p, h)
            h.close()
    p.console("gamerule minecraft:show_advancement_messages true")
    return out
