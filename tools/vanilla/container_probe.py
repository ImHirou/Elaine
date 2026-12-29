#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""What does a server do with a chest, a furnace, a crafting grid and TNT - and with a smoker, a
blast furnace, a barrel and chests of copper? Record it, on vanilla and on ours, and diff.

    tools/vanilla/compare.py container_probe [--noise]  # both servers, both recordings, the diff
    tools/vanilla/compare.py container_probe -k anvil   # the anvil alone (-k stations: the menus without a block entity)
    tools/vanilla/compare.py container_probe -k bundle  # bundles, in every menu and in a hand
    tools/vanilla/compare.py container_probe -k dyeing  # one group of the crafting recipes that work out what they make
    container_probe.py record <port> <out.json> <nameA> <nameB> <console> [--only=anvil,stations]
    container_probe.py diff <vanilla.json> <ours.json>

`record` joins two bots (tests/integration/mcproto.py, offline mode, creative): B acts, A stands
three blocks away and watches - and reaches into B's chest once. B places a chest and opens it,
moves stacks, the two have it open together, B makes it a double chest and breaks half of it;
crafts in its inventory's grid and at a crafting table; feeds a furnace and breaks it; feeds a
smoker and a blast furnace; fills a barrel, with A looking into it; makes pairs of copper chests of
different ages and waxes; mends, combines and names things on an anvil, creative and - with three levels - in
survival; cuts stone at a stonecutter, weaves a banner at a loom, grinds enchantments off at a grindstone, works
an axe and a chestplate at a smithing table and makes a map larger and locks it at a cartography table; lights a
TNT beside a second one. Every packet either of them receives about a menu, a block, a block
event, a sound, an explosion, primed TNT or an item on the ground is logged per step. `diff`
lines two recordings up step by step.

The reference is the vanilla server, run under the rules in AGENTS.md. tools/vanilla/compare.py
starts it and ours and hands `record` the console of each: the probe keeps a server in step by
it (pace.py) - the game stands still but for the ticks a step asks for - so a recording is the
same script at the same ticks on either server, and waits for no clock.
(Vanilla needs gamemode=creative, level-type=flat, spawn-protection=0.)

Reading the diff:
  * The console takes the bots to a spot of their own, far from the world's spawn (pace.py,
    `place`): the crater this recording leaves is in nobody's way, and compare.py gives vanilla
    a world of its own for a session.
  * What is chance on one server is chance between two: a spilled stack falls into pieces of
    10 to 30, and a bot picks up what slides its way - from then on its inventory is another
    in every menu it is sent. Record each server twice and believe what differs in both pairs.
  * Positions are written relative to the block B stands on when it begins, so that the two
    servers' spawn points do not matter. Entity ids, UUIDs and sound seeds are cut.
  * What is random in vanilla is not compared value by value: the pitch of a chest's lid, which
    way a primed TNT hops (its height is compared, tick by tick), which blocks an explosion
    takes and what lies about afterwards (`diff ... -v` prints the counts). Where the TNT hops
    decides more than it seems: towards the second TNT it bumps into it, and from then on its
    position is sent exactly instead of in steps - on either server.
  * The steps are cut by the clock, not by the tick: a chest's five-tick recount can fall on
    either side of a step's end, and then two neighbouring steps differ by one block event each.
  * Of the sounds only those static_ids.hpp names are compared: a block being placed, footsteps and
    the slimes of a flat world are left out; one arm swing stands for vanilla's two per click.
  * Known differences are listed in docs/architecture.md ("Blocks that do something").
"""
from __future__ import annotations

import json
import struct
import sys
import time
import zlib
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tests" / "integration"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import plat  # noqa: E402
plat.utf8_mode()  # (before mcproto reads the generated headers)
import mcproto as mc  # noqa: E402
from inventory_probe import Actor, PICKUP, QUICK_CRAFT, QUICK_MOVE, SWAP, THROW  # noqa: E402
from pace import Lockstep, console_of  # noqa: E402
from mcproto import ITEM, varint  # noqa: E402

MENU = {"container_set_content", "container_set_slot", "set_cursor_item", "set_player_inventory", "container_close",
        "container_set_data", "open_screen"}
# What a chest of any kind and a barrel are heard as: at a pitch that is drawn.
LID_SOUNDS = {v for k, v in mc.SOUND.items() if k.startswith(("kBlockChest", "kBlockCopperChest", "kBlockBarrel", "kBlockEnderChest"))}
# ...and an enchanting table that is used: "level.getRandom().nextFloat() * 0.1f + 0.9f".
RANDOM_PITCH = {s: (0.9, 1.0) for s in LID_SOUNDS | {mc.SOUND["kBlockEnchantmentTableUse"]}}
# What goes into a bundle and comes out: "0.8f + random.nextFloat() * 0.4f" (what does not go in: 1).
RANDOM_PITCH |= {mc.SOUND[k]: (0.8, 1.2) for k in ("kItemBundleInsert", "kItemBundleRemoveOne", "kItemBundleDropContents")}
ENCHANTMENT_MENU = mc.MENUS["kEnchantment"]
WORLD = {"block_update", "section_blocks_update", "block_event", "sound", "explode", "block_entity_data", "level_event"}
ENTITY = {"add_entity", "set_entity_data", "remove_entities", "move_entity_pos", "move_entity_pos_rot", "entity_position_sync",
          "set_entity_motion", "add_entity_motion", "swing_animation", "bundle_delimiter"}
TNT, ITEM_ENTITY = mc.ENTITY_TYPE["kTnt"], mc.ENTITY_TYPE["kItem"]


class Prober(Actor):
    # (system_chat: what /data says of a bot's enchanting seed, for the vectors - not compared)
    logged = MENU | WORLD | ENTITY | {"disconnect", "update_recipes", "system_chat"}

    def __init__(self, port: int, name: str):
        super().__init__(port, name)
        self.window = 0   # container id of the screen that is open

    def pump(self, seconds: float) -> None:
        before = len(self.log)
        super().pump(seconds)
        for name, data in self.log[before:]:
            if name == "open_screen":
                self.window = mc.Reader(bytes.fromhex(data)).varint()
            elif name == "container_close":
                self.window = 0

    def use(self, pos: tuple, face: int = 1, hand: int = 0, cursor: tuple = (0.5, 1.0, 0.5)) -> None:
        self.seq = getattr(self, "seq", 0) + 1
        self.c.send("use_item_on", varint(hand) + mc.pack_block_pos(*pos) + varint(face) + struct.pack(">fff", *cursor) +
                    b"\x00\x00" + varint(self.seq))

    def dig(self, pos: tuple) -> None:
        self.seq = getattr(self, "seq", 0) + 1
        self.c.send("player_action", varint(0) + mc.pack_block_pos(*pos) + b"\x01" + varint(self.seq))

    def wclick(self, slot: int, button: int, kind: int) -> None:
        """container_click on the open screen, reporting no prediction."""
        body = varint(self.window) + varint(self.state_id) + struct.pack(">hb", slot, button) + varint(kind) + varint(0)
        self.c.send("container_click", body + mc.hashed_stack(None))
        self.lock.sync()

    def close(self) -> None:
        self.c.send("container_close", varint(self.window))
        self.window = 0


ENCHANTMENT = {n: i for i, n in enumerate(mc.load_registry("enchantment"))}


def record(port: int, out_path: str, name_a: str, name_b: str, console: str, only: set | None = None) -> None:
    """`only`: the parts to play, by a word of their names - "anvil", "stations", "brewing", "lectern", "beacon",
    "enchanting", and the crafting recipes that work out what they make: "dyeing", "banner_copy", "assembled" (tipped
    arrows, a shield, a pot), "book_copy", "repair", "fireworks", "map_extend" (played by themselves alone); the rest
    is one script."""
    steps: list[dict] = []
    lock = Lockstep(console_of(console))    # the game stands still but for the ticks of a step (pace.py)
    a, b = Prober(port, name_a), Prober(port, name_b)
    for bot in (a, b):
        bot.begin(lock)
    lock.place((a, b), "container " + name_a + name_b)
    lock.console("gamerule minecraft:random_tick_speed 0")      # (grass under a shelf turns to dirt when a draw says so)

    def step(name: str, action=None, ticks: int = 6):
        """Run `action`, let the game take `ticks` ticks, then log what arrived."""
        mark_a, mark_b = len(a.log), len(b.log)
        if action:
            action()
        lock.step(ticks)
        steps.append({"step": name, "A": a.log[mark_a:], "B": b.log[mark_b:]})
        print(f"{name}: A {len(a.log) - mark_a}, B {len(b.log) - mark_b} packets")

    def walk(bot, x: float, z: float):
        for _ in range(60):
            dx, dz = x - bot.pos[0], z - bot.pos[2]
            if abs(dx) < 1e-9 and abs(dz) < 1e-9:
                return
            bot.move(dx=max(-2.0, min(2.0, dx)), dz=max(-2.0, min(2.0, dz)))
            bot.tick_end()
            lock.mark()     # (one move a loop of the server)

    # A spot of its own for every pair of names, in the chunk the bots spawned in or the next.
    spot = zlib.crc32((name_a + name_b).encode()) % 49
    ox = int(b.pos[0] // 16) * 16 + 2 + spot % 7 * 2
    oz = int(b.pos[2] // 16) * 16 + 1 + spot // 7 * 2
    oy = int(b.pos[1]) - 1      # the block they stand on
    walk(b, ox + 0.5, oz + 0.5)
    walk(a, ox + 3.5, oz + 0.5)
    for bot in (a, b):
        bot.look(0.0, 0.0)      # south: +z
    lock.sync()                 # (the last step of the walk has been heard)
    origin = (ox, oy, oz)

    def at(dx: int, dy: int, dz: int) -> tuple:
        return (ox + dx, oy + dy, oz + dz)

    # What the join brought, before anything was done: the recipe property sets among it.
    steps.append({"step": "joined", "A": [x for x in a.log if x[0] == "update_recipes"], "B": [x for x in b.log if x[0] == "update_recipes"]})
    step("settled", ticks=10)

    # ---- the menus without a block entity: a stonecutter, a loom, a grindstone, a smithing table, a cartography table
    def button(index: int) -> None:
        b.c.send("container_button_click", varint(b.window) + varint(index))

    def enchanted(**levels) -> bytes:
        ids = sorted((ENCHANTMENT["minecraft:" + name], level) for name, level in levels.items())
        return varint(len(ids)) + b"".join(varint(i) + varint(level) for i, level in ids)

    def stations():
        clear = lambda: [b.give(slot, None) for slot in range(9, 45)]   # noqa: E731
        step("B takes a stonecutter and stone", lambda: (clear(), b.give(36, "kStonecutter"), b.give(37, "kStone", 3),
                                                         b.give(38, "kDirt", 2)))
        step("B places the stonecutter", lambda: (b.select(0), b.use(at(0, 0, 2))))
        step("B opens the stonecutter", lambda: b.use(at(0, 1, 2)))
        step("B shift-clicks its stone into the stonecutter", lambda: b.wclick(30, 0, QUICK_MOVE))
        step("B chooses the fourth recipe", lambda: button(3))
        step("B chooses it again, and one there is none of", lambda: (button(3), button(40)))
        step("B takes one of the stonecutter's result", lambda: b.wclick(1, 0, PICKUP))
        step("B puts it into its inventory", lambda: b.wclick(2, 0, PICKUP))
        step("B shift-clicks the stonecutter's result", lambda: b.wclick(1, 0, QUICK_MOVE))
        step("B shift-clicks dirt, then puts it into the stonecutter by hand",
             lambda: (b.wclick(31, 0, QUICK_MOVE), b.wclick(31, 0, PICKUP), b.wclick(0, 0, PICKUP)))
        step("B chooses the first recipe of dirt", lambda: button(0))
        step("B closes the stonecutter", b.close)
        step("B opens the stonecutter again", lambda: b.use(at(0, 1, 2)))
        step("A breaks the stonecutter B looks into", lambda: a.dig(at(0, 1, 2)))

        step("B takes a loom, banners and dye", lambda: (
            clear(), b.give(36, "kLoom"), b.give(37, "kWhiteBanner", 3), b.give(38, "kRedDye", 3), b.give(39, "kFlowerBannerPattern"),
            b.give(40, "kStone")))
        step("B places the loom", lambda: (b.select(0), b.use(at(0, 0, 2))))
        step("B opens the loom", lambda: b.use(at(0, 1, 2)))
        step("B shift-clicks a stone at the loom", lambda: b.wclick(35, 0, QUICK_MOVE))
        step("B shift-clicks its banners into the loom", lambda: b.wclick(32, 0, QUICK_MOVE))
        step("B shift-clicks its dye into the loom", lambda: b.wclick(33, 0, QUICK_MOVE))
        step("B chooses the sixth pattern", lambda: button(5))
        step("B chooses a pattern there is none of", lambda: button(32))
        step("B takes the loom's result", lambda: b.wclick(3, 0, PICKUP))
        step("B puts the banner into its inventory", lambda: b.wclick(4, 0, PICKUP))
        step("B shift-clicks the pattern item into the loom", lambda: b.wclick(34, 0, QUICK_MOVE))
        step("B shift-clicks the loom's result", lambda: b.wclick(3, 0, QUICK_MOVE))
        step("B takes the pattern item out", lambda: b.wclick(2, 0, QUICK_MOVE))
        step("B chooses the sixth pattern again and double-clicks with such a banner on the cursor",
             lambda: (button(5), b.wclick(4, 0, PICKUP), b.wclick(5, 0, 6)))
        step("B closes the loom", b.close)
        step("B breaks the loom", lambda: b.dig(at(0, 1, 2)))

        # (Little enough to grind off that nobody comes to its fifth level: how much experience lies there is drawn.)
        step("B takes a grindstone and what it grinds", lambda: (
            clear(), b.give(36, "kGrindstone"),
            b.give(37, "kIronPickaxe", 1, {"kEnchantments": enchanted(efficiency=2, vanishing_curse=1), "kDamage": varint(100)}),
            b.give(38, "kIronPickaxe", 1, {"kDamage": varint(200), "kEnchantments": enchanted(unbreaking=1, vanishing_curse=1)}),
            b.give(39, "kEnchantedBook", 1, {"kStoredEnchantments": enchanted(sharpness=2)}),
            b.give(40, "kStone"), b.give(41, "kDiamondSword", 1, {"kEnchantments": enchanted(binding_curse=1, vanishing_curse=1)})))
        step("B places the grindstone", lambda: (b.select(0), b.use(at(0, 0, 2))))
        step("B opens the grindstone", lambda: b.use(at(0, 1, 2)))
        step("B shift-clicks a stone at the grindstone", lambda: b.wclick(34, 0, QUICK_MOVE))
        step("B shift-clicks the first pickaxe into the grindstone", lambda: b.wclick(31, 0, QUICK_MOVE))
        step("B shift-clicks the second pickaxe into the grindstone", lambda: b.wclick(32, 0, QUICK_MOVE))
        step("B takes the grindstone's result", lambda: b.wclick(2, 0, PICKUP), ticks=10)
        step("B puts the pickaxe into its inventory", lambda: b.wclick(3, 0, PICKUP))
        step("B shift-clicks the book into the grindstone", lambda: b.wclick(33, 0, QUICK_MOVE))
        step("B shift-clicks the grindstone's result", lambda: b.wclick(2, 0, QUICK_MOVE), ticks=10)
        step("B shift-clicks the cursed sword into the grindstone", lambda: b.wclick(35, 0, QUICK_MOVE))
        step("B takes the sword's curses as they are", lambda: b.wclick(2, 0, PICKUP), ticks=10)
        step("B closes the grindstone", b.close)
        step("B breaks the grindstone", lambda: b.dig(at(0, 1, 2)))
        step("B looks down and places a grindstone", lambda: (b.look(0.0, 90.0), b.use(at(1, 0, 2)), b.look(0.0, 0.0)))
        step("B breaks that grindstone", lambda: b.dig(at(1, 1, 2)))

        step("B takes a smithing table and what it works", lambda: (
            clear(), b.give(36, "kSmithingTable"), b.give(37, "kNetheriteUpgradeSmithingTemplate", 2),
            b.give(38, "kDiamondAxe", 1, {"kDamage": varint(7)}), b.give(39, "kNetheriteIngot", 3), b.give(40, "kIronChestplate"),
            b.give(41, "kCoastArmorTrimSmithingTemplate", 2), b.give(42, "kStone")))
        step("B places the smithing table", lambda: (b.select(0), b.use(at(0, 0, 2))))
        step("B opens the smithing table", lambda: b.use(at(0, 1, 2)))
        step("B shift-clicks a stone at the smithing table", lambda: b.wclick(37, 0, QUICK_MOVE))
        step("B shift-clicks the template into the smithing table", lambda: b.wclick(32, 0, QUICK_MOVE))
        step("B shift-clicks the axe into the smithing table", lambda: b.wclick(33, 0, QUICK_MOVE))
        step("B shift-clicks the ingots into the smithing table", lambda: b.wclick(34, 0, QUICK_MOVE))
        step("B takes the smithing table's result", lambda: b.wclick(3, 0, PICKUP))
        step("B puts the axe into its inventory", lambda: b.wclick(4, 0, PICKUP))
        step("B shift-clicks the chestplate into the smithing table", lambda: b.wclick(35, 0, QUICK_MOVE))
        step("B takes the template of netherite out", lambda: b.wclick(0, 0, QUICK_MOVE))
        step("B shift-clicks the template of the coast in", lambda: b.wclick(36, 0, QUICK_MOVE))
        step("B shift-clicks the smithing table's result", lambda: b.wclick(3, 0, QUICK_MOVE))
        step("B puts the trimmed chestplate back, under the same template",
             lambda: b.wclick(39, 0, QUICK_MOVE))
        step("B closes the smithing table", b.close)
        step("B breaks the smithing table", lambda: b.dig(at(0, 1, 2)))

        # ---- a cartography table, and the map an empty map makes
        def make_map() -> None:
            b.seq = getattr(b, "seq", 0) + 1
            b.c.send("use_item", varint(0) + varint(b.seq) + struct.pack(">ff", 0.0, 0.0))

        step("B takes a cartography table and what maps are made of", lambda: (
            clear(), b.give(36, "kCartographyTable"), b.give(37, "kMap", 3), b.give(38, "kPaper", 2), b.give(39, "kGlassPane")))
        step("B uses an empty map", lambda: (b.select(1), make_map()))
        step("B places the cartography table", lambda: (b.select(0), b.use(at(0, 0, 2))))
        step("B opens the cartography table", lambda: b.use(at(0, 1, 2)))
        step("B shift-clicks paper, the pane and its map into the cartography table",
             lambda: (b.wclick(32, 0, QUICK_MOVE), b.wclick(33, 0, QUICK_MOVE), b.wclick(34, 0, QUICK_MOVE)))
        step("B takes the larger map", lambda: b.wclick(2, 0, PICKUP))
        step("B puts the larger map in", lambda: b.wclick(0, 0, PICKUP))
        step("B takes the paper out and puts the pane in", lambda: (b.wclick(1, 0, QUICK_MOVE), b.wclick(33, 0, QUICK_MOVE)))
        step("B shift-clicks the locked map out", lambda: b.wclick(2, 0, QUICK_MOVE))
        step("B puts the locked map in with paper", lambda: (b.wclick(38, 0, QUICK_MOVE), b.wclick(3, 0, QUICK_MOVE)))
        step("B swaps the paper for its empty maps", lambda: (b.wclick(1, 0, QUICK_MOVE), b.wclick(31, 0, QUICK_MOVE)))
        step("B takes the two maps", lambda: b.wclick(2, 0, PICKUP))
        step("B closes the cartography table", b.close)
        step("B breaks the cartography table", lambda: b.dig(at(0, 1, 2)))
        step("B empties its inventory", clear)

    b.give(36, "kChest", 2), b.give(37, "kStone", 20), b.give(38, "kOakLog", 3), b.give(39, "kCraftingTable")
    b.give(40, "kFurnace"), b.give(41, "kCobblestone", 3), b.give(42, "kTnt", 2), b.give(43, "kFlintAndSteel")
    b.give(44, "kOakPlanks", 8)
    step("B fills its hotbar", ticks=4)

    def finish() -> None:
        lock.console("gamerule minecraft:random_tick_speed 3")
        lock.close()
        for bot in (a, b):
            bot.c.close()
        Path(out_path).write_text(json.dumps({"origin": origin, "ids": {"A": a.entity_id, "B": b.entity_id}, "steps": steps}))
        print(f"wrote {out_path}")

    # ---- an anvil (played before the TNT - or alone: `only`)
    def anvil() -> None:
        ench = lambda name, level: varint(1) + varint(ENCHANTMENT["minecraft:" + name]) + varint(level)
        rename = lambda name: (b.c.send("rename_item", mc.mc_str(name)), lock.sync())
        # (A stack has one enchantment at the most here: vanilla writes two in the order of a map by identity.)
        step("B empties its hotbar and takes an anvil", lambda: (
            [b.give(slot, None) for slot in range(36, 45)], b.give(36, "kAnvil"),
            b.give(37, "kIronPickaxe", 1, {"kDamage": varint(200)}), b.give(38, "kIronIngot", 9),
            b.give(39, "kDiamondSword", 1, {"kEnchantments": ench("sharpness", 2)}),
            b.give(40, "kDiamondSword", 1, {"kEnchantments": ench("sharpness", 2), "kDamage": varint(100)}),
            b.give(41, "kEnchantedBook", 1, {"kStoredEnchantments": ench("smite", 1)}),
            b.give(42, "kStone", 5), b.give(43, "kIronPickaxe", 1, {"kDamage": varint(100)}),
            b.give(44, "kIronPickaxe", 1, {"kDamage": varint(100)})))
        step("B places the anvil", lambda: (b.select(0), b.use(at(0, 0, 2))))
        step("B opens the anvil", lambda: b.use(at(0, 1, 2)))
        step("B shift-clicks a worn pickaxe onto it: nothing to do", lambda: b.wclick(31, 0, QUICK_MOVE))
        step("...and ingots: four of them mend it, for four levels", lambda: b.wclick(32, 0, QUICK_MOVE))
        step("B names it: five levels", lambda: rename("Pick"))
        step("B names it the same again, then nothing: four", lambda: (rename("Pick"), rename("")))
        step("B names it once more and takes it: the anvil is heard", lambda: (rename("Pick"), b.wclick(2, 0, PICKUP)))
        step("B puts it into its inventory, and the ingots left", lambda: (b.wclick(3, 0, PICKUP), b.wclick(1, 0, QUICK_MOVE)))
        step("two swords of sharpness II, one worn: sharpness III", lambda: (b.wclick(33, 0, QUICK_MOVE), b.wclick(34, 0, QUICK_MOVE)))
        step("B takes the sword and puts it back onto the anvil", lambda: (b.wclick(2, 0, PICKUP), b.wclick(0, 0, PICKUP)))
        step("a book of smite with it: they do not go together", lambda: b.wclick(35, 0, QUICK_MOVE))
        step("B takes both off; stone, named: a level, whatever it cost before",
             lambda: (b.wclick(0, 0, QUICK_MOVE), b.wclick(1, 0, QUICK_MOVE), b.wclick(36, 0, QUICK_MOVE), rename("Rock")))
        step("B takes two of the five with the right button: all five come", lambda: b.wclick(2, 1, PICKUP))
        step("B puts them down, a pickaxe onto the anvil, and closes: it comes back",
             lambda: (b.wclick(5, 0, PICKUP), b.wclick(37, 0, QUICK_MOVE), b.close()))
        # In survival: the levels are paid - and twelve times in a hundred the anvil chips, which is chance.
        step("B, in survival with three levels, opens the anvil",
             lambda: (lock.console(f"gamemode survival {name_b}"), lock.console(f"experience add {name_b} 3 levels"), lock.sync(),
                      b.use(at(0, 1, 2))))
        step("a pickaxe and ingots: two levels", lambda: (b.wclick(37, 0, QUICK_MOVE), b.wclick(32, 0, QUICK_MOVE)))
        step("B takes it: one level left", lambda: b.wclick(2, 0, PICKUP), ticks=8)
        step("the next costs two again: it stays where it is",
             lambda: (b.wclick(6, 0, PICKUP), b.wclick(38, 0, QUICK_MOVE), b.wclick(2, 0, PICKUP)))
        step("B closes the anvil and is creative again", lambda: (b.close(), lock.console(f"gamemode creative {name_b}")))
        step("B breaks the anvil", lambda: b.dig(at(0, 1, 2)), ticks=10)

    # ---- a brewing stand (as the anvil: before the TNT, or alone)
    def brewing() -> None:
        water = {"kPotionContents": b"\x01" + varint(0) + b"\x00\x00\x00"}     # Potions.WATER, the first of its registry
        stand = at(0, 1, 2)
        step("B empties its hotbar and takes a brewing stand", lambda: (
            [b.give(slot, None) for slot in range(36, 45)], b.give(36, "kBrewingStand"),
            b.give(37, "kPotion", 1, water), b.give(38, "kPotion", 1, water), b.give(39, "kNetherWart", 3),
            b.give(40, "kBlazePowder", 2), b.give(41, "kDirt", 5), b.give(42, "kGlassBottle", 4),
            b.give(43, "kSplashPotion", 1, water)))
        step("B places the brewing stand", lambda: (b.select(0), b.use(at(0, 0, 2))))
        step("B opens the brewing stand", lambda: b.use(stand))
        step("B shift-clicks two bottles of water: one a place", lambda: (b.wclick(33, 0, QUICK_MOVE), b.wclick(34, 0, QUICK_MOVE)))
        step("...glass bottles: one into the third place, the rest stay", lambda: b.wclick(38, 0, QUICK_MOVE))
        step("...dirt: to the other half of the inventory", lambda: b.wclick(37, 0, QUICK_MOVE))
        step("...blaze powder: the fuel", lambda: b.wclick(36, 0, QUICK_MOVE), ticks=3)
        step("...nether wart: the reagent, and it brews", lambda: b.wclick(35, 0, QUICK_MOVE), ticks=12)
        step("B takes the nether wart off: the brew is over", lambda: b.wclick(3, 0, PICKUP), ticks=4)
        step("B puts one back with the right button: it begins anew", lambda: b.wclick(3, 1, PICKUP), ticks=6)
        step("A opens the brewing stand too", lambda: a.use(stand), ticks=4)
        step("B takes the glass bottle out and puts the splash potion there", ticks=4,
             action=lambda: (b.wclick(2, 0, QUICK_MOVE), b.wclick(39, 0, QUICK_MOVE)))
        step("both close", lambda: (b.close(), a.close()))
        step("the console sets one that is five ticks from done, and B opens it", ticks=3, action=lambda: (
            lock.console("setblock {} {} {} minecraft:brewing_stand{{BrewTime:5,Fuel:7,Items:[{{Slot:0b,id:\"minecraft:potion\","
                         "components:{{\"minecraft:potion_contents\":{{potion:\"minecraft:water\"}}}}}},{{Slot:2b,id:"
                         "\"minecraft:lingering_potion\",components:{{\"minecraft:potion_contents\":{{potion:"
                         "\"minecraft:awkward\"}}}}}},{{Slot:3b,id:\"minecraft:nether_wart\",count:2}}]}}".format(*at(2, 1, 2))),
            lock.sync(), b.use(at(2, 1, 2))))
        step("it is done: the water is awkward, the awkward potion is as it was, the stand is heard", ticks=10)
        step("B takes the awkward potion and closes", lambda: (b.wclick(0, 0, PICKUP), b.wclick(5, 0, PICKUP), b.close()))
        # (Set to air, not broken: who picks up what a stand spills is chance.)
        step("the console takes both stands away", ticks=4, action=lambda: [
            lock.console("setblock {} {} {} minecraft:air".format(*pos)) for pos in (stand, at(2, 1, 2))])

    # ---- a lectern (likewise)
    def lectern() -> None:
        button = lambda bot, n: (bot.c.send("container_button_click", varint(bot.window) + varint(n)), lock.sync())
        page = lambda text: mc.nbt(text) + b"\x00"
        written = {"kWrittenBookContent": mc.mc_str("Title") + b"\x00" + mc.mc_str("Author") + varint(0) + varint(3) +
                   page("one") + page("two") + page("three") + b"\x00"}
        writable = {"kWritableBookContent": varint(2) + mc.mc_str("first") + b"\x00" + mc.mc_str("second") + b"\x00"}
        desk = at(0, 1, 2)
        step("B empties its hotbar and takes a lectern and books", lambda: (
            [b.give(slot, None) for slot in range(36, 45)], b.give(36, "kLectern"), b.give(37, "kWrittenBook", 1, written),
            b.give(38, "kWritableBook", 1, writable), b.give(39, "kBook", 1), b.give(40, "kStone", 5)))
        step("B places the lectern", lambda: (b.select(0), b.use(at(0, 0, 2))))
        step("B clicks it with a stone, with a plain book, with an empty hand: nothing", ticks=4,
             action=lambda: (b.select(4), b.use(desk), lock.sync(), b.select(3), b.use(desk), lock.sync(), b.select(8), b.use(desk)))
        step("B lays the written book on it", lambda: (b.select(1), b.use(desk)), ticks=4)
        step("B opens it: the book, resolved now, at its first page", lambda: b.use(desk), ticks=3)
        step("A opens it too", lambda: a.use(desk), ticks=3)
        step("B turns a page", lambda: button(b, 2), ticks=5)
        step("...and another, and one more: there is none", lambda: (button(b, 2), button(b, 2)), ticks=5)
        step("...a page back", lambda: button(b, 1), ticks=5)
        step("...to the third at once, then to a page far beyond the book", lambda: (button(b, 102), button(b, 190)), ticks=5)
        # (A click on its one slot - which its screen does not show - is not played: vanilla takes the book for it.)
        step("a button there is none of", lambda: button(b, 7), ticks=3)
        step("B takes the book: both screens close", lambda: button(b, 3), ticks=5)
        step("B lays the book and quill on it and opens it", lambda: (b.select(2), b.use(desk), lock.sync(), b.use(desk)), ticks=4)
        step("B turns its page", lambda: button(b, 2), ticks=5)
        step("A breaks the lectern under B's screen: the book lies on it", lambda: a.dig(desk), ticks=10)

    def beacon() -> None:
        # (A count of its levels comes every eightieth tick of the game - which tick that is, is each server's: a
        # step that waits for one runs eighty-one.)
        heart = at(0, 1, 3)
        effect = lambda e: b"\x01" + varint(mc.EFFECT[e])
        step("the console builds a pyramid of iron and a beacon on it; eighty ticks: it counts one level", ticks=81,
             action=lambda: (lock.console("fill {} {} {} {} {} {} minecraft:iron_block".format(*at(-1, 0, 2), *at(1, 0, 4))),
                             lock.console("setblock {} {} {} minecraft:beacon".format(*heart))))
        step("B empties its hotbar and takes iron", lambda: (
            [b.give(slot, None) for slot in range(36, 45)], b.give(36, "kIronIngot", 3), b.give(37, "kIronIngot", 1)))
        step("B opens the beacon: one level, no effects", lambda: (b.select(8), b.use(heart)), ticks=3)
        step("B shift-clicks three ingots: they do not go in", lambda: b.wclick(28, 0, QUICK_MOVE))
        step("...one: it is the payment", lambda: b.wclick(29, 0, QUICK_MOVE))
        step("B's screen chooses speed: paid for, heard", lambda: b.c.send("set_beacon", effect("kSpeed") + b"\x00"), ticks=3)
        step("B closes; red glass over the beacon, stone over that: eighty-one ticks", ticks=81,
             action=lambda: (b.close(), lock.console("setblock {} {} {} minecraft:red_stained_glass".format(*at(0, 2, 3))),
                             lock.console("setblock {} {} {} minecraft:stone".format(*at(0, 3, 3)))))
        step("the stone taken away, and a block of the pyramid: eighty-one ticks - it deactivates", ticks=81,
             action=lambda: (lock.console("setblock {} {} {} minecraft:air".format(*at(0, 3, 3))),
                             lock.console("setblock {} {} {} minecraft:air".format(*at(1, 0, 4)))))
        step("B opens it again", lambda: b.use(heart), ticks=3)
        step("...and haste besides, with nothing paid: the screen of no vanilla client sends it - B is sent away",
             lambda: b.c.send("set_beacon", effect("kHaste") + b"\x01" + varint(mc.EFFECT["kHaste"])), ticks=3)

    def enchanting() -> None:
        # Two bots that are new: the seed of each is nought on either server (Player's constructor), and so are the
        # offers - for every item and every count of bookshelves - and the one enchantment each makes. What the seed
        # is after that is each server's own draw: the steps behind it are vectors, not compared (emit-enchanting).
        table = at(0, 1, 3)
        console = lambda line: lock.console(line)   # noqa: E731
        setblock = lambda dx, dy, dz, what: console("setblock {} {} {} minecraft:{}".format(*at(dx, dy, dz), what))  # noqa: E731
        items = ["kDiamondSword", "kBow", "kIronPickaxe", "kGoldenHelmet", "kTrident", "kCrossbow", "kBook", "kStick"]

        def take() -> None:
            for bot in (a, b):
                for slot in range(9, 45):
                    bot.give(slot, None)
            for i, item in enumerate(items):
                b.give(36 + i, item)
            b.give(44, "kLapisLazuli", 2)
            a.give(36, "kBook")
            a.give(37, "kLapisLazuli", 3)
        step("the console sets an enchanting table; the bots take what they enchant",
             lambda: (setblock(0, 1, 3, "enchanting_table"), take()))
        # (Thirty-one: a fifth level is heard - if the player is a hundred of its ticks older than its last one, which
        # under the lockstep is each server's.)
        step("both in survival with thirty-one levels", lambda: [console(line) for line in (
            f"gamemode survival {name_b}", f"gamemode survival {name_a}", f"experience add {name_b} 31 levels",
            f"experience add {name_a} 31 levels")])
        step("B opens the table: nothing offered, its seed nought", lambda: (b.select(0), b.use(table)), ticks=3)
        for i, item in enumerate(items):
            step(f"B shift-clicks its {item[1:]} onto the table: what it is offered", lambda i=i: b.wclick(29 + i, 0, QUICK_MOVE))
            step("...and back", lambda: b.wclick(0, 0, QUICK_MOVE))
        step("a stick that is not there to shift-click: the table takes one item at a time", lambda: b.wclick(36, 0, QUICK_MOVE))

        def shelves(n: int) -> None:
            # The far row at the bottom, the far row at the top, then the sides - as many as `n`.
            places = [(x, 1, 5) for x in range(-2, 3)] + [(x, 2, 5) for x in range(-2, 3)] + \
                     [(x, y, z) for z in (2, 3, 4) for x in (-2, 2) for y in (1, 2)]
            for k, (x, y, z) in enumerate(places):
                setblock(x, y, z, "bookshelf" if k < n else "air")
        for n in (1, 6, 15, 22):
            step(f"{n} bookshelves; the sword back onto the table", lambda n=n: (shelves(n), b.wclick(29, 0, QUICK_MOVE)))
            step(f"...the book with {n}", lambda: (b.wclick(0, 0, QUICK_MOVE), b.wclick(35, 0, QUICK_MOVE)))
            step("...and the book back", lambda: b.wclick(0, 0, QUICK_MOVE))
        step("a torch between a shelf and the table: that shelf is no shelf", lambda: (
            setblock(-1, 1, 4, "torch"), b.wclick(29, 0, QUICK_MOVE)))
        step("...and it gone", lambda: (b.wclick(0, 0, QUICK_MOVE), setblock(-1, 1, 4, "air"), b.wclick(29, 0, QUICK_MOVE)))
        step("B takes the third offer without lapis: nothing", lambda: button(2))
        step("B shift-clicks its two lapis beside the sword", lambda: b.wclick(37, 0, QUICK_MOVE))
        step("...the third offer wants three: nothing", lambda: button(2))
        step("...an offer there is none of: nothing", lambda: button(3))
        step("B takes the second offer: two levels, two lapis, the sword enchanted, the table heard", lambda: button(1))
        step("A opens the table too, and lays its book and lapis on it", lambda: (
            a.select(0), a.use(table), lock.sync(), a.wclick(29, 0, QUICK_MOVE), a.wclick(30, 0, QUICK_MOVE)), ticks=3)
        step("A takes the first offer: its book becomes an enchanted book", lambda: a.c.send(
            "container_button_click", varint(a.window) + varint(0)))
        step("both close: what is on their tables comes back", lambda: (a.close(), b.close()))
        # ---- vectors: B, an operator in creative mode now, asks its seed and takes an offer, again and again. The
        # offers and what they give are drawn from a seed each server draws for itself: not compared - what vanilla
        # did is what tests/unit/enchanting_test.cpp holds this server's arithmetic to (emit-enchanting).
        step("vectors: B an operator in creative", lambda: (console(f"op {name_b}"), console(f"gamemode creative {name_b}")))
        step("vectors: B opens the table", lambda: b.use(table), ticks=3)
        cases = [("kDiamondSword", 0, 0), ("kBook", 0, 1), ("kBow", 22, 2), ("kIronPickaxe", 3, 1), ("kGoldenHelmet", 8, 2),
                 ("kTrident", 15, 0), ("kCrossbow", 22, 1), ("kBook", 22, 2), ("kDiamondChestplate", 5, 2),
                 ("kFishingRod", 12, 1), ("kBook", 7, 0), ("kNetheriteAxe", 22, 2), ("kGoldenSword", 22, 1),
                 ("kBook", 15, 1), ("kMace", 10, 2), ("kLeatherBoots", 2, 0), ("kDiamondHoe", 22, 2), ("kBook", 4, 2)]
        for item, n, option in cases:
            step(f"vectors: {item} {n} {option}", lambda item=item, n=n, option=option: (
                shelves(n), b.give(36, item), b.give(37, None), b.c.send("chat_command", mc.mc_str("data get entity @s XpSeed")),
                lock.sync(), b.wclick(29, 0, QUICK_MOVE), lock.sync(), button(option), lock.sync(), b.wclick(0, 0, QUICK_MOVE)))
        step("vectors: B closes", b.close)

    # ---- the recipes that work out what they make, a part a group (alone: `-k dyeing`, ...). A crafting table at the
    # stations' place; window slots: 0 the result, 1..9 the grid row by row, 10..36 the inventory, 37..45 the hotbar.
    def table(what: str, stacks: list) -> None:
        """B empties its inventory, takes a crafting table and `stacks` - (item, count[, components]) into the hotbar
        after it, window slots 38.. - places the table and opens it."""
        step(f"{what}: B takes a crafting table and what it crafts", lambda: (
            [b.give(slot, None) for slot in range(9, 45)], b.give(36, "kCraftingTable"),
            [b.give(37 + i, *s) for i, s in enumerate(stacks)]))
        step(f"{what}: B places the crafting table", lambda: (b.select(0), b.use(at(0, 0, 2))))
        step(f"{what}: B opens it", lambda: b.use(at(0, 1, 2)))

    def lay(name: str, cells: dict) -> None:
        """A step: of the stack in each window slot named, one into each cell named, the rest back where it was."""
        def act():
            for source, into in cells.items():
                b.wclick(source, 0, PICKUP)
                for cell in into:
                    b.wclick(cell, 1, PICKUP)
                b.wclick(source, 0, PICKUP)
        step(name, act)

    def table_done(what: str) -> None:
        step(f"{what}: B closes the table - the grid comes back - and breaks it", lambda: (b.close(), b.dig(at(0, 1, 2))))

    PATTERN = {n: i for i, n in enumerate(mc.load_registry("banner_pattern"))}
    layers = lambda *pairs: varint(len(pairs)) + b"".join(varint(PATTERN["minecraft:" + p] + 1) + varint(c) for p, c in pairs)  # noqa: E731

    def into_barrel(what: str, crafter_items: str) -> None:
        """A crafter facing a barrel, with these stacks (SNBT); a signal makes it craft, and B looks into the barrel:
        what the crafter put out - the result, then what the grid left - lies there in the order it came."""
        crafter, barrel = at(-2, 1, 3), at(-1, 1, 3)
        step(f"{what}: the console sets a crafter facing a barrel", lambda: (
            lock.console("setblock %d %d %d minecraft:barrel" % barrel),
            lock.console("setblock %d %d %d minecraft:crafter[orientation=east_up]{Items:[%s]}" % (*crafter, crafter_items))))
        step(f"{what}: a signal: four ticks on, the crafter crafts", ticks=8,
             action=lambda: lock.console("setblock %d %d %d minecraft:redstone_block" % at(-2, 2, 3)))
        step(f"{what}: B opens the barrel", lambda: b.use(barrel), ticks=3)
        # (Closed first: a barrel taken away under its screen is heard to shut or not by which comes first.)
        step(f"{what}: B closes it", b.close, ticks=3)
        step(f"{what}: the console takes all three away", lambda: [
            lock.console("setblock %d %d %d minecraft:air" % p) for p in (at(-2, 2, 3), crafter, barrel)])

    def dyeing() -> None:
        w = "dyeing"
        table(w, [("kLeatherHelmet",), ("kLeatherHelmet",), ("kRedDye", 3), ("kYellowDye", 2), ("kWolfArmor",), ("kWhiteDye",),
                  ("kBlackDye",), ("kLeatherHorseArmor",)])
        lay(f"{w}: a helmet and a red dye", {38: [1], 40: [2]})
        step(f"{w}: B takes the red helmet and puts it into its inventory", lambda: (b.wclick(0, 0, PICKUP), b.wclick(10, 0, PICKUP)))
        lay(f"{w}: the red helmet and a yellow dye, the other way round", {41: [1], 10: [5]})
        step(f"{w}: B shift-clicks the helmet out", lambda: b.wclick(0, 0, QUICK_MOVE))
        lay(f"{w}: the wolf's armour, a white and a black dye", {42: [1], 43: [2], 44: [3]})
        step(f"{w}: B takes the armour and puts it into its inventory", lambda: (b.wclick(0, 0, PICKUP), b.wclick(11, 0, PICKUP)))
        lay(f"{w}: a helmet, the horse's armour and a dye: nothing", {39: [1], 45: [2], 40: [3]})
        table_done(w)

    def banner_copy() -> None:
        w = "banner_copy"
        patterned = {"kBannerPatterns": layers(("stripe_bottom", 14), ("cross", 11))}
        table(w, [("kWhiteBanner", 2, patterned), ("kWhiteBanner", 3), ("kBlackBanner",)])
        lay(f"{w}: a banner with patterns and a plain one", {38: [1], 39: [5]})
        step(f"{w}: B takes the copy - the banner with patterns stays", lambda: b.wclick(0, 0, PICKUP))
        step(f"{w}: B puts the copy into its inventory", lambda: b.wclick(10, 0, PICKUP))
        lay(f"{w}: two plain banners more, in one cell", {39: [5, 5]})
        step(f"{w}: B shift-clicks: a copy for each", lambda: b.wclick(0, 0, QUICK_MOVE))
        lay(f"{w}: a black banner beside it: nothing", {40: [2]})
        table_done(w)
        into_barrel(w, '{Slot:0b,id:"minecraft:white_banner",count:1,components:{"minecraft:banner_patterns":'
                       '[{pattern:"minecraft:stripe_bottom",color:"red"}]}},{Slot:4b,id:"minecraft:white_banner",count:1}')

    def assembled() -> None:
        w = "assembled"
        potion = {"kPotionContents": b"\x01" + varint(5) + b"\x00\x00\x00"}
        table(w, [("kArrow", 8), ("kLingeringPotion", 1, potion), ("kShield",), ("kBlackBanner", 1, {"kBannerPatterns": layers(("cross", 0))}),
                  ("kBrick", 2), ("kAnglerPotterySherd",), ("kArmsUpPotterySherd",), ("kRedBanner",)])
        lay(f"{w}: eight arrows about a lingering potion", {38: [1, 2, 3, 4, 6, 7, 8, 9], 39: [5]})
        step(f"{w}: B shift-clicks the tipped arrows", lambda: b.wclick(0, 0, QUICK_MOVE))
        lay(f"{w}: a shield and a banner with patterns", {40: [1], 41: [5]})
        step(f"{w}: B takes the shield and puts it into its inventory", lambda: (b.wclick(0, 0, PICKUP), b.wclick(10, 0, PICKUP)))
        lay(f"{w}: the shield with patterns and a plain red banner: nothing", {10: [1], 45: [2]})
        step(f"{w}: B shift-clicks the two out", lambda: (b.wclick(1, 0, QUICK_MOVE), b.wclick(2, 0, QUICK_MOVE)))
        lay(f"{w}: bricks behind and to the right, sherds to the left and before", {42: [2, 6], 43: [4], 44: [8]})
        step(f"{w}: B takes the pot", lambda: (b.wclick(0, 0, PICKUP), b.wclick(20, 0, PICKUP)))
        table_done(w)

    def book_copy() -> None:
        w = "book_copy"
        written = {"kWrittenBookContent": mc.mc_str("Title") + b"\x00" + mc.mc_str("Author") + varint(0) + varint(1) +
                   mc.nbt("one") + b"\x00" + b"\x00"}
        table(w, [("kWrittenBook", 1, written), ("kWritableBook",), ("kWritableBook",), ("kWritableBook",), ("kWritableBook",)])
        lay(f"{w}: the book and two books and quills", {38: [1], 39: [2], 40: [3]})
        step(f"{w}: B takes the two copies - the book stays - and puts them into its inventory",
             lambda: (b.wclick(0, 0, PICKUP), b.wclick(20, 0, PICKUP)))
        step(f"{w}: B shift-clicks the original out", lambda: b.wclick(1, 0, QUICK_MOVE))
        lay(f"{w}: a copy and a book and quill", {20: [1], 41: [2]})
        step(f"{w}: B takes the copy of the copy", lambda: (b.wclick(0, 0, PICKUP), b.wclick(21, 0, PICKUP)))
        step(f"{w}: B shift-clicks the copy out: onto the other", lambda: b.wclick(1, 0, QUICK_MOVE))
        lay(f"{w}: the copy of the copy and a book and quill: nothing", {21: [1], 42: [2]})
        table_done(w)

    def repair() -> None:
        w = "repair"
        # (One enchantment a stack: vanilla writes two in the order of a map by identity.)
        table(w, [("kIronPickaxe", 1, {"kEnchantments": enchanted(vanishing_curse=1), "kDamage": varint(100)}),
                  ("kIronPickaxe", 1, {"kEnchantments": enchanted(efficiency=3), "kDamage": varint(200)}), ("kStonePickaxe",)])
        lay(f"{w}: two iron pickaxes", {38: [1], 39: [9]})
        step(f"{w}: B takes the pickaxe and puts it into its inventory", lambda: (b.wclick(0, 0, PICKUP), b.wclick(10, 0, PICKUP)))
        lay(f"{w}: the iron pickaxe and a stone one: nothing", {10: [1], 40: [2]})
        table_done(w)

    def fireworks() -> None:
        w = "fireworks"
        table(w, [("kGunpowder", 8), ("kRedDye", 2), ("kBlueDye", 2), ("kFireCharge",), ("kDiamond",), ("kGlowstoneDust",),
                  ("kPaper", 3), ("kFeather",)])
        lay(f"{w}: gunpowder and a red dye", {38: [1], 39: [2]})
        step(f"{w}: B takes the star", lambda: (b.wclick(0, 0, PICKUP), b.wclick(10, 0, PICKUP)))
        lay(f"{w}: a fire charge, a blue dye, gunpowder, a diamond, glowstone", {41: [1], 40: [2], 38: [3], 42: [4], 43: [5]})
        step(f"{w}: B takes the large star", lambda: (b.wclick(0, 0, PICKUP), b.wclick(11, 0, PICKUP)))
        lay(f"{w}: the red star and a blue dye", {10: [1], 40: [2]})
        step(f"{w}: B takes the star that fades", lambda: (b.wclick(0, 0, PICKUP), b.wclick(12, 0, PICKUP)))
        lay(f"{w}: paper, three gunpowder and the large star", {44: [1], 38: [2, 3, 4], 11: [5]})
        step(f"{w}: B shift-clicks the rockets", lambda: b.wclick(0, 0, QUICK_MOVE))
        lay(f"{w}: paper and gunpowder", {44: [1], 38: [2]})
        step(f"{w}: B takes the rockets", lambda: (b.wclick(0, 0, PICKUP), b.wclick(13, 0, PICKUP)))
        lay(f"{w}: two gunpowder, a red dye and a feather: nothing", {38: [1, 2], 39: [3], 45: [4]})
        table_done(w)

    def map_extend() -> None:
        w = "map_extend"
        table(w, [("kPaper", 8), ("kMap",)])
        step(f"{w}: B uses an empty map: map 0, into the first free place of its hotbar", lambda: (
            b.close(), b.select(2), setattr(b, "seq", getattr(b, "seq", 0) + 1),
            b.c.send("use_item", varint(0) + varint(b.seq) + struct.pack(">ff", 0.0, 0.0))))
        step(f"{w}: B opens the table again", lambda: (b.select(0), b.use(at(0, 1, 2))))
        lay(f"{w}: the map amid eight paper", {40: [5], 38: [1, 2, 3, 4, 6, 7, 8, 9]})
        step(f"{w}: B shift-clicks the larger map out: map 1", lambda: b.wclick(0, 0, QUICK_MOVE))
        table_done(w)
        into_barrel(w, '{Slot:4b,id:"minecraft:filled_map",count:1,components:{"minecraft:map_id":0}},' +
                       ",".join('{Slot:%db,id:"minecraft:paper",count:1}' % s for s in (0, 1, 2, 3, 5, 6, 7, 8)))

    # ---- bundles: what is put on one, what one is put on, what the wheel picks, in every menu that treats a slot of its own
    # way, and in a hand. (B's own menu: 1..4 its grid, 5..8 armour, 9..35 the inventory, 36..44 the hotbar.)
    def bundle() -> None:
        w = "bundle"
        size = lambda item, n: varint(ITEM[item]) + varint(1) + varint(1) + varint(0) + varint(mc.COMPONENT["kMaxStackSize"]) + varint(n)  # noqa: E731
        plain = lambda item, n=1: varint(ITEM[item]) + varint(n) + varint(0) + varint(0)     # noqa: E731
        holds = lambda *stacks: {"kBundleContents": varint(len(stacks)) + b"".join(stacks)}  # noqa: E731
        pick = lambda slot, index: b.c.send("bundle_item_selected", varint(slot) + varint(index & 0xFFFFFFFF))   # noqa: E731
        left = lambda *slots: [b.wclick(s, 0, PICKUP) for s in slots]       # noqa: E731
        right = lambda *slots: [b.wclick(s, 1, PICKUP) for s in slots]      # noqa: E731
        away = lambda: b.wclick(-999, 0, PICKUP)                            # noqa: E731

        def clear(*stacks) -> None:
            """An empty inventory, but for these: (slot, item, count, components)."""
            for slot in range(1, 46):
                b.give(slot, None)
            for slot, *stack in stacks:
                b.give(slot, *stack)

        step(f"{w}: B takes one, and things to put into it", lambda: clear(
            (9, "kBundle"), (10, "kStone", 40), (11, "kStone", 40), (12, "kEnderPearl", 16), (13, "kShulkerBox"), (14, "kDiamondSword"),
            (15, "kRedBundle"), (16, "kDirt", 5)))
        step(f"{w}: taken up, onto 40 stone: they go in", lambda: left(9, 10))
        step(f"{w}: onto 40 more: 24 of them", lambda: left(11))
        step(f"{w}: once more: it is full", lambda: left(11))
        step(f"{w}: the right button on an empty slot: 64 come out", lambda: right(20))
        step(f"{w}: once more: nothing is in it, and it stays on the cursor", lambda: right(21))
        step(f"{w}: onto a shulker box: that does not go in", lambda: left(13))
        step(f"{w}: onto a sword, which is all it holds; then onto pearls", lambda: left(14, 12))
        step(f"{w}: the right button on the pearls: they change places", lambda: right(12))
        step(f"{w}: pearls onto the full one that lies there now", lambda: left(12))
        step(f"{w}: put down, the right button takes the sword out, and puts it down", lambda: (left(23), right(12), left(24)))
        step(f"{w}: pearls, dirt and 16 stone onto it", lambda: (left(23, 12), left(16, 12), left(11, 12)))
        step(f"{w}: what the right button takes out: stone on top, dirt, pearls", lambda: (right(12), left(25), right(12), left(26), right(12), left(27)))
        step(f"{w}: an empty one in an empty one, that one in a third", lambda: (
            left(15, 12), b.give(28, "kBlueBundle"), left(12, 28)))
        step(f"{w}: they come out again, one after another", lambda: (right(28), right(29), right(29), left(30)))
        step(f"{w}: closing what is open changes nothing", b.close)

        three = holds(plain("kStone", 3), plain("kDirt", 2), plain("kEnderPearl"))
        step(f"{w}: one of three things", lambda: clear((9, "kBundle", 1, three), (10, "kStick", 7)))
        step(f"{w}: the wheel picks the third: it comes out", lambda: (pick(9, 2), lock.sync(), right(9), left(20)))
        step(f"{w}: the second, twice - which is none: the first comes out", lambda: (pick(9, 1), pick(9, 1), lock.sync(), right(9), left(21)))
        step(f"{w}: one there is not, and a slot there is not", lambda: (pick(9, 7), pick(200, 0), pick(-5, 0), lock.sync(), right(9), left(22)))
        step(f"{w}: picked, and taken up: not picked any more", lambda: (
            clear((9, "kBundle", 1, three)), pick(9, 1), lock.sync(), left(9), right(20)))
        step(f"{w}: picked, and moved by a key: it is picked still", lambda: (
            left(9), pick(9, 1), lock.sync(), b.wclick(9, 3, SWAP), right(39), left(21)))
        step(f"{w}: picked, and something put onto it with the right button: they change places", lambda: (
            clear((9, "kBundle", 1, three), (10, "kStick", 7)), pick(9, 1), lock.sync(), left(10), right(9), right(20)))
        step(f"{w}: picked, and something put in: the second is another now", lambda: (
            clear((9, "kBundle", 1, three), (10, "kStick", 7)), pick(9, 1), lock.sync(), left(10, 9), right(9), left(20)))

        step(f"{w}: more in one than goes in (a creative client's): nothing more does", lambda: (
            clear((9, "kBundle", 1, holds(plain("kDiamondSword"), plain("kDiamondSword"), plain("kStone", 5))), (10, "kDirt")), left(10, 9)))
        step(f"{w}: what comes out of it", lambda: (left(20), right(9), left(21), right(9), left(22)))
        step(f"{w}: sizes whose sum is no fraction: at the first click it is empty", lambda: (
            clear((9, "kBundle", 1, holds(*[size("kStone", n) for n in (97, 89, 83, 79, 73)])), (10, "kDirt", 2)), right(9)))
        step(f"{w}: two of a size in one", lambda: (clear((9, "kBundle", 2, {"kMaxStackSize": varint(16)}), (10, "kDirt", 2)), left(10, 9), right(9)))
        step(f"{w}: a hive with a bee in it is all it holds, an empty one is a sixty-fourth", lambda: (
            clear((9, "kBundle"), (10, "kBeehive", 1, {"kBees": varint(1) + varint(mc.ENTITY_TYPE["kBee"]) + b"\x0a\x00" + varint(0) + varint(600)}),
                  (11, "kBeehive", 3)), left(11, 9), left(10, 9), left(20), right(9), left(21), left(10, 9), left(11, 9)))

        step(f"{w}: in the grid with dye: it is dyed with what it holds", lambda: (
            clear((9, "kBundle", 1, holds(plain("kStone", 3))), (10, "kGreenDye", 2), (11, "kDirt", 9)), left(9, 1), left(10, 2)))
        step(f"{w}: dirt onto the one in the grid: the green one holds it too", lambda: left(11, 1))
        step(f"{w}: dirt onto the result, and the right button on it: neither", lambda: (left(11, 0), left(11), right(0)))
        step(f"{w}: the result taken", lambda: left(0, 20))
        step(f"{w}: onto a result: four planks go in, and a log is used up", lambda: (
            clear((9, "kBundle"), (10, "kOakLog", 3)), left(10, 1), left(9, 0)))
        step(f"{w}: 61 stone are in it: four planks are too many, and none goes in", lambda: (
            left(20), b.give(9, "kBundle", 1, holds(plain("kStone", 61))), left(9, 0), left(9)))
        step(f"{w}: the right button on an empty head slot: stone is no helmet, a pumpkin is one", lambda: (
            clear((9, "kBundle", 1, holds(plain("kStone", 2), plain("kCarvedPumpkin", 2)))), left(9), right(5), right(20), right(5)))
        step(f"{w}: onto what is worn: it comes off, and the other goes on", lambda: (left(5), left(9)))
        step(f"{w}: a drag over one slot with a bundle in it is a click on it", lambda: (
            clear((9, "kBundle"), (10, "kStone", 9)), left(10), b.wclick(-999, 0, QUICK_CRAFT), b.wclick(9, 1, QUICK_CRAFT),
            b.wclick(-999, 2, QUICK_CRAFT)))
        step(f"{w}: shift-click, a double click, the throwing key", lambda: (
            b.wclick(9, 0, QUICK_MOVE), left(36), b.wclick(20, 0, 6), left(9), b.wclick(9, 0, THROW)), ticks=10)
        step(f"{w}: it lies there, and comes back", ticks=60)

        # ---- in a chest, which A looks into
        step(f"{w}: B places a chest", lambda: (
            clear((36, "kChest"), (37, "kBundle"), (38, "kStone", 40), (39, "kDirt", 9)), b.select(0), b.use(at(0, 0, 2))))
        step(f"{w}: both open it", lambda: (b.use(at(0, 1, 2)), a.use(at(0, 1, 2))))
        step(f"{w}: B lays the bundle and stone into it", lambda: (left(55, 0), left(56, 1)))
        step(f"{w}: stone onto the bundle in it", lambda: left(1, 0))
        step(f"{w}: A puts something of its own onto it", lambda: (a.give(20, "kStick", 5), a.wclick(27 + 11, 0, PICKUP), a.wclick(0, 0, PICKUP)))
        step(f"{w}: A takes the sticks out again", lambda: (a.wclick(0, 1, PICKUP), a.wclick(9, 0, PICKUP)))
        step(f"{w}: B picks the second of two, and closes: it is picked still when it is opened again", lambda: (
            left(57, 0), pick(0, 1), b.close(), pick(0, -1)))
        step(f"{w}: B opens it and takes one out", lambda: (b.use(at(0, 1, 2)), lock.sync(), right(0), left(10)), ticks=8)
        step(f"{w}: B empties it", lambda: [b.wclick(s, 0, QUICK_MOVE) for s in range(27)])
        step(f"{w}: both close", lambda: (a.close(), b.close()), ticks=12)
        step(f"{w}: B breaks the chest", lambda: b.dig(at(0, 1, 2)), ticks=10)

        # ---- on an anvil and in a furnace
        step(f"{w}: B places an anvil", lambda: (
            clear((36, "kAnvil"), (37, "kBundle"), (38, "kStone", 40)), b.select(0), b.use(at(0, 0, 2)), lock.sync(), b.use(at(0, 1, 2))))
        step(f"{w}: one on it, with a name", lambda: (b.wclick(31, 0, QUICK_MOVE), b.c.send("rename_item", mc.mc_str("Bag")), lock.sync()))
        step(f"{w}: stone into the one on the anvil: what it makes holds it too", lambda: left(32, 0))
        step(f"{w}: the result is taken", lambda: left(2, 5))
        step(f"{w}: B closes the anvil and breaks it", lambda: (b.close(), b.dig(at(0, 1, 2))))

        # ---- in a hand
        step(f"{w}: B holds one of three things and uses it: all fall out", lambda: (
            clear((36, "kBundle", 1, three)), b.select(0), b.c.send("use_item", varint(0) + varint(900) + struct.pack(">ff", *b.rot))), ticks=24)
        step(f"{w}: B lets go of it", lambda: b.c.send("player_action", varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0)))
        step(f"{w}: they come back, or lie where they fell", ticks=8)
        step(f"{w}: the console takes them away", lambda: lock.console("kill @e[type=item]"))
        step(f"{w}: an empty one used", lambda: (
            clear((45, "kBundle")), b.c.send("use_item", varint(1) + varint(901) + struct.pack(">ff", *b.rot))), ticks=6)
        step(f"{w}: B lets go of that", lambda: b.c.send("player_action", varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0)))

        # ---- on the ground, destroyed
        lies = lambda item: "summon minecraft:item %d %d %d {PickupDelay:32767s,Item:{%s}}" % (*at(-3, 3, 4), item)   # noqa: E731
        end = "damage @e[type=item,limit=1] 20 minecraft:cactus"
        step(f"{w}: one with stone and dirt in it lies there", lambda: lock.console(lies(
            'id:"minecraft:bundle",count:1,components:{"minecraft:bundle_contents":[{id:"minecraft:stone",count:3},{id:"minecraft:dirt",count:2}]}')))
        step(f"{w}: it is destroyed, and they lie there", lambda: lock.console(end))
        step(f"{w}: the console takes those away", lambda: lock.console("kill @e[type=item]"))
        step(f"{w}: a shulker box with stone in it lies there", lambda: lock.console(lies(
            'id:"minecraft:shulker_box",count:1,components:{"minecraft:container":[{slot:4,item:{id:"minecraft:stone",count:3}}]}')))
        step(f"{w}: it is destroyed", lambda: lock.console(end))
        step(f"{w}: the console takes that away", lambda: lock.console("kill @e[type=item]"))

    parts = {"anvil": anvil, "bundle": bundle, "station": stations, "brewing": brewing, "lectern": lectern, "beacon": beacon,
             "enchanting": enchanting, "dyeing": dyeing, "banner_copy": banner_copy, "assembled": assembled,
             "book_copy": book_copy, "repair": repair, "fireworks": fireworks, "map_extend": map_extend}
    if only:                    # the parts that are played by themselves, where the bots stand
        for word, part in parts.items():
            if any(word in asked for asked in only):
                part()
        return finish()

    # ---- a chest
    step("B places a chest two blocks ahead", lambda: (b.select(0), b.use(at(0, 0, 2))))
    step("B opens it", lambda: b.use(at(0, 1, 2)))
    step("B shift-clicks its stone into it", lambda: b.wclick(55, 0, QUICK_MOVE))
    step("A opens the same chest", lambda: a.use(at(0, 1, 2)))
    step("B takes half of the stone", lambda: b.wclick(0, 1, PICKUP))
    step("both keep it open for 12 ticks", ticks=12)
    step("B closes", b.close)
    step("A closes", a.close)
    # The chest becomes a double one while A has it open: what happens to A's screen, and whose lid is up.
    step("A opens the single chest again", lambda: a.use(at(0, 1, 2)))
    step("B places a second chest beside it", lambda: b.use(at(1, 0, 2)))
    step("A keeps the screen it has for 12 ticks", ticks=12)
    step("B opens the double chest", lambda: b.use(at(1, 1, 2)))
    step("A, still in its screen, takes the stone", lambda: a.wclick(0, 0, PICKUP))
    step("A puts it back and closes", lambda: (a.wclick(0, 0, PICKUP), a.close()))
    step("A opens it too", lambda: a.use(at(0, 1, 2)))
    step("A closes", a.close)
    step("A breaks the half with the stone in it", lambda: a.dig(at(0, 1, 2)), ticks=10)
    step("B breaks the other half", lambda: b.dig(at(1, 1, 2)))

    # The same with the second chest placed the other way: sneaking, against the side of the
    # one A has open (a click on a chest's side without the sneak key would open it).
    def sneak(bot, on: bool) -> None:
        bot.c.send("player_input", bytes([0x20 if on else 0]))   # the shift bit of player_input

    step("B places a chest further along", lambda: (b.give(36, "kChest", 4), b.select(0), b.use(at(3, 0, 2))))
    step("A opens that one", lambda: a.use(at(3, 1, 2)))
    step("B, sneaking, places another against its west side",
         lambda: (sneak(b, True), b.use(at(3, 1, 2), face=4, cursor=(0.0, 0.5, 0.5)), sneak(b, False)))
    step("A keeps its screen for 12 ticks more", ticks=12)
    step("A closes that screen", a.close)
    step("B opens the pair", lambda: b.use(at(2, 1, 2)))
    step("B closes it", b.close)
    step("B breaks one of the pair", lambda: b.dig(at(2, 1, 2)))
    step("B breaks the other", lambda: b.dig(at(3, 1, 2)))

    # ---- crafting
    step("B: a log into the inventory's grid", lambda: b.give(1, "kOakLog", 2))
    step("B takes the planks", lambda: b.click(0, 0, PICKUP))
    step("B puts them into the inventory", lambda: b.click(9, 0, PICKUP))
    step("B: the grid is emptied", lambda: b.give(1, None))
    step("B places a crafting table", lambda: (b.select(3), b.use(at(0, 0, 2))))
    step("B opens it", lambda: b.use(at(0, 1, 2)))
    step("B picks up its planks", lambda: b.wclick(45, 0, PICKUP))
    for slot in (1, 2, 4, 5):
        step(f"B puts one plank into cell {slot}", lambda slot=slot: b.wclick(slot, 1, PICKUP))
    step("B shift-clicks the result", lambda: b.wclick(0, 0, QUICK_MOVE))
    step("B puts planks into two cells and takes the sticks", lambda: (b.wclick(1, 1, PICKUP), b.wclick(4, 1, PICKUP), b.wclick(0, 0, PICKUP)))
    step("B puts a plank into the grid and closes", lambda: (b.wclick(5, 1, PICKUP), b.close()))
    step("B breaks the table", lambda: b.dig(at(0, 1, 2)))

    # ---- a furnace
    step("B places a furnace", lambda: (b.select(4), b.use(at(0, 0, 2))))
    step("B opens it", lambda: b.use(at(0, 1, 2)))
    step("B shift-clicks cobblestone, then a log, then planks", lambda: (b.wclick(35, 0, QUICK_MOVE), b.wclick(32, 0, QUICK_MOVE), b.wclick(38, 0, QUICK_MOVE)))
    step("it burns for 10 ticks", ticks=10)
    step("B takes the cobblestone out", lambda: b.wclick(0, 0, PICKUP))
    step("B breaks the furnace", lambda: b.dig(at(0, 1, 2)), ticks=10)

    # The rest happens ten blocks north of what was spilled so far, and a block further from B
    # than before: whether a bot picks up an item that slides its way is chance, and what it
    # has picked up is in every menu it is sent from then on.
    near = at
    walk(b, ox + 0.5, oz - 9.5)
    walk(a, ox + 3.5, oz - 9.5)
    for bot in (a, b):
        bot.look(0.0, 0.0)

    def at(dx: int, dy: int, dz: int) -> tuple:     # noqa: F811
        return (ox + dx, oy + dy, oz - 10 + dz + 1)
    step("the two walk north", ticks=10)

    # ---- a smoker and a blast furnace: each with what it cooks, what the other cooks, and coal
    for n, block in enumerate(("kSmoker", "kBlastFurnace")):
        what = "smoker" if n == 0 else "blast furnace"
        step(f"B empties its hotbar and takes a {what}", lambda block=block: (
            [b.give(slot, None) for slot in range(36, 45)], b.give(36, block), b.give(37, "kBeef", 3),
            b.give(38, "kIronOre", 3), b.give(39, "kCoal", 2)))
        step(f"B places the {what}", lambda: (b.select(0), b.use(at(0, 0, 2))))
        step(f"B opens the {what}", lambda: b.use(at(0, 1, 2)))
        step(f"B shift-clicks beef, ore and coal into the {what}",
             lambda: (b.wclick(31, 0, QUICK_MOVE), b.wclick(32, 0, QUICK_MOVE), b.wclick(33, 0, QUICK_MOVE)))
        step(f"the {what} burns for 10 ticks", ticks=10)
        step(f"B takes out of the {what} what cooks and puts it back", lambda: (b.wclick(0, 0, PICKUP), b.wclick(0, 0, PICKUP)))
        step(f"the {what} burns for 10 ticks more", ticks=10)
        step(f"B closes the {what}", b.close)
        step(f"B breaks the {what}", lambda: b.dig(at(0, 1, 2)), ticks=10)

    # ---- a barrel
    step("B takes barrels and stone", lambda: ([b.give(slot, None) for slot in range(36, 45)], b.give(36, "kBarrel", 2),
                                               b.give(37, "kStone", 20)))
    step("B places a barrel", lambda: (b.select(0), b.use(at(0, 0, 2))))
    step("B opens the barrel", lambda: b.use(at(0, 1, 2)))
    step("B shift-clicks its stone into the barrel", lambda: b.wclick(55, 0, QUICK_MOVE))
    step("A opens the barrel too", lambda: a.use(at(0, 1, 2)))
    step("both keep the barrel open for 12 ticks", ticks=12)
    step("B closes the barrel", b.close)
    step("A closes the barrel", a.close)
    step("B looks down and places a second barrel", lambda: (b.look(0.0, 90.0), b.use(at(1, 0, 2)), b.look(0.0, 0.0)))
    step("B opens the second barrel", lambda: b.use(at(1, 1, 2)))
    step("B closes the second barrel", b.close)
    step("B breaks the barrel with the stone in it", lambda: b.dig(at(0, 1, 2)), ticks=10)
    step("B breaks the other barrel", lambda: b.dig(at(1, 1, 2)))

    # ---- copper chests: an old one and a new one become a pair of the new block
    step("B takes copper chests", lambda: (
        [b.give(slot, None) for slot in range(36, 45)], b.give(36, "kOxidizedCopperChest", 2), b.give(37, "kCopperChest", 2),
        b.give(38, "kStone", 20), b.give(39, "kWaxedOxidizedCopperChest", 2), b.give(40, "kExposedCopperChest", 2),
        b.give(41, "kWaxedCopperChest", 2), b.give(42, "kChest", 2)))
    step("B places an oxidized copper chest", lambda: (b.select(0), b.use(at(0, 0, 2))))
    step("B opens the oxidized chest", lambda: b.use(at(0, 1, 2)))
    step("B shift-clicks stone into the oxidized chest", lambda: b.wclick(56, 0, QUICK_MOVE))
    step("B closes the oxidized chest", b.close)
    step("A opens the oxidized chest", lambda: a.use(at(0, 1, 2)))
    step("B places a new copper chest beside it", lambda: (b.select(1), b.use(at(1, 0, 2))))
    step("A keeps the copper screen for 12 ticks", ticks=12)
    step("A closes the copper screen", a.close)
    step("B opens the copper pair", lambda: b.use(at(1, 1, 2)))
    step("B closes the copper pair", b.close)
    step("B places a wooden chest beside the pair", lambda: (b.select(6), b.use(at(2, 0, 2))))
    step("B breaks the wooden chest", lambda: b.dig(at(2, 1, 2)))
    step("B breaks the copper half with the stone", lambda: b.dig(at(0, 1, 2)), ticks=10)
    step("B breaks the other copper half", lambda: b.dig(at(1, 1, 2)))
    step("B places a waxed oxidized copper chest", lambda: (b.select(3), b.use(at(0, 0, 2))))
    step("B places an exposed one beside the waxed", lambda: (b.select(4), b.use(at(1, 0, 2))))
    step("B breaks those two", lambda: (b.dig(at(0, 1, 2)), b.dig(at(1, 1, 2))))
    step("B places a waxed copper chest", lambda: (b.select(5), b.use(at(0, 0, 2))))
    step("B places an oxidized one beside the waxed", lambda: (b.select(0), b.use(at(1, 0, 2))))
    step("B breaks those two as well", lambda: (b.dig(at(0, 1, 2)), b.dig(at(1, 1, 2))))
    step("B places a waxed oxidized copper chest again", lambda: (b.select(3), b.use(at(0, 0, 2))))
    step("B places a waxed new one beside the waxed", lambda: (b.select(5), b.use(at(1, 0, 2))))
    step("B breaks the waxed pair", lambda: (b.dig(at(0, 1, 2)), b.dig(at(1, 1, 2))))
    # ---- ender chests: two blocks and one content - its opener's own
    step("B takes ender chests and stone", lambda: ([b.give(slot, None) for slot in range(36, 45)], b.give(36, "kEnderChest", 2),
                                                    b.give(37, "kStone", 20)))
    step("B places an ender chest", lambda: (b.select(0), b.use(at(0, 0, 2))))
    step("B opens the ender chest", lambda: b.use(at(0, 1, 2)))
    step("B shift-clicks its stone into the ender chest", lambda: b.wclick(55, 0, QUICK_MOVE))
    step("A opens the ender chest too: its own, which is empty", lambda: a.use(at(0, 1, 2)))
    step("both keep the ender chest open for 12 ticks", ticks=12)
    step("B closes the ender chest", b.close)
    step("A closes the ender chest", a.close)
    step("B places a second ender chest", lambda: b.use(at(1, 0, 2)))
    step("B opens the second ender chest: its stone is in it", lambda: b.use(at(1, 1, 2)))
    step("B takes half of the stone out of the second ender chest and closes", lambda: (b.wclick(0, 1, PICKUP), b.close()))
    step("B breaks the second ender chest, and opens the first", lambda: (b.dig(at(1, 1, 2)), b.use(at(0, 1, 2))))
    step("A breaks the first ender chest under B's screen", lambda: a.dig(at(0, 1, 2)), ticks=10)
    anvil()
    stations()
    brewing()
    lectern()
    step("B takes TNT again", lambda: ([b.give(slot, None) for slot in range(36, 45)], b.give(42, "kTnt", 2),
                                       b.give(43, "kFlintAndSteel")))
    walk(b, ox + 0.5, oz + 0.5)
    walk(a, ox + 3.5, oz + 0.5)
    for bot in (a, b):
        bot.look(0.0, 0.0)
    at = near
    step("the two walk back", ticks=10)

    # ---- TNT
    step("B places two TNT, four blocks ahead", lambda: (b.select(6), b.use(at(0, 0, 4)), b.use(at(1, 0, 4))))
    step("B lights the first", lambda: (b.select(7), b.use(at(0, 1, 4))), ticks=20)
    step("the fuse burns", ticks=70)
    step("after the first explosion", ticks=40)
    finish()


# ----------------------------------------------------------------------------- diff

def _rel(pos, origin) -> tuple:
    return tuple(p - o for p, o in zip(pos, origin))


def _stacks(name: str, r) -> str:
    """A menu packet that carries stacks, as what it says: a stack's components by name - vanilla writes a patch
    in the order its map has them (the order they were set in), this server by type."""
    def stack() -> str:
        read = mc.read_item(r)
        if not read:
            return "-"
        plain = lambda v: sorted(v.items()) if isinstance(v, dict) else v   # noqa: E731 (enchantments: a map, in its order)
        comps = " ".join(f"{k}={plain(v)!r}" for k, v in sorted(read[2].items())) if len(read) > 2 and read[2] else ""
        return f"{read[1]}x{read[0]}" + (f"[{comps}]" if comps else "")
    if name == "container_set_content":
        head = f"{r.varint()} state {r.varint()}"
        return f"{head}: " + ",".join(stack() for _ in range(r.varint())) + f" cursor {stack()}"
    if name == "container_set_slot":
        return f"{r.varint()} state {r.varint()} slot {r.i16()}: {stack()}"
    if name == "set_player_inventory":
        return f"slot {r.varint()}: {stack()}"
    return stack()


def _normalise(rec: dict, who: str) -> dict[str, list]:
    origin = rec["origin"]
    kinds: dict[int, str] = {}     # entity id -> "tnt1", "item3"
    counts = {"tnt": 0, "item": 0}
    out = {}
    menu = None     # the type of the menu open last
    for st in rec["steps"]:
        rows = []
        blocks, items = {}, []
        for name, hexdata in st[who]:
            r = mc.Reader(bytes.fromhex(hexdata))
            if name in ("container_set_content", "container_set_slot", "set_cursor_item", "set_player_inventory"):
                rows.append((name, _stacks(name, r)))
            elif name == "open_screen":
                r.varint()
                menu = r.varint()
                rows.append((name, hexdata))
            elif name == "container_set_data":
                window, index, value = r.varint(), r.i16(), r.i16()
                # An enchanting table's seed, once its player has enchanted something: each server's draw.
                drawn = menu == ENCHANTMENT_MENU and index == 3 and value != 0
                rows.append((name, f"{window} {index} {'(drawn)' if drawn else value}"))
            elif name == "container_close":
                rows.append((name, hexdata))
            elif name == "block_update":
                pos, state = mc.parse_block_update(r)
                blocks[_rel(pos, origin)] = state
            elif name == "section_blocks_update":
                for pos, state in mc.parse_section_blocks_update(r).items():
                    blocks[_rel(pos, origin)] = state
            elif name == "block_event":
                pos = _rel(mc.unpack_block_pos(r.u64()), origin)
                rows.append((name, f"{pos} {r.u8()} {r.u8()} block {r.varint()}"))
            elif name == "sound":
                sound, source = r.varint() - 1, r.varint()
                pos = tuple(v / 8 - o for v, o in zip((r.i32(), r.i32(), r.i32()), origin))
                volume, pitch = r.f32(), r.f32()
                low, high = RANDOM_PITCH.get(sound, (0.0, 0.0))
                text = f"{sound} source {source} at {pos} volume {volume:g} pitch {f'{low}..{high}' if low <= pitch < high else pitch}"
                # Only the sounds static_ids.hpp names: a flat world is full of slimes, who walks has footsteps, and
                # a placed block sounds as its type says (docs/architecture.md lists what this server does not make).
                # (A beacon's hum is every eightieth tick of the game - whose game is it: each server has a time of its own.)
                ours = sound in mc.SOUND.values() and sound != mc.SOUND["kBlockBeaconAmbient"]
                rows.append((name if ours else "  (not compared)", text if ours else "sound " + text))
            elif name == "explode":
                c = (r.f64(), r.f64(), r.f64())
                radius, count = r.f32(), r.i32()
                rest = r.d[r.i:].hex()
                rows.append((name, f"y {c[1] - origin[1]:.5f} radius {radius} rest {rest}"))
                rows.append(("  (not compared)", f"{count} blocks, centre {tuple(round(v - o, 2) for v, o in zip(c, origin))}"))
            elif name == "add_entity":
                eid = r.varint()
                r.take(16)
                etype = r.varint()
                pos = (r.f64(), r.f64(), r.f64())
                if etype in (TNT, ITEM_ENTITY):
                    kind = "tnt" if etype == TNT else "item"
                    counts[kind] += 1
                    kinds[eid] = f"{kind}{counts[kind]}"
                    if etype == TNT:
                        rows.append((name, f"{kinds[eid]} at {_rel(pos, origin)}"))
            elif name == "set_entity_data":
                eid = r.varint()
                if eid not in kinds:
                    continue
                data = mc.read_entity_data(r)
                data.pop(mc.DATA["kNoGravity"], None)
                if kinds[eid].startswith("item"):
                    if mc.ITEM_DATA["kItem"] in data:
                        items.append(data[mc.ITEM_DATA["kItem"]][1][:2])
                elif data:
                    rows.append((name, f"{kinds[eid]} {sorted(data.items())}"))
            elif name in ("move_entity_pos", "move_entity_pos_rot"):
                eid = r.varint()
                if kinds.get(eid, "").startswith("tnt"):
                    props = r.u8()
                    if props & 2:   # (VecDelta.Stepped: whether it is begun at once, and one step)
                        r.bool(), r.varint()
                    r.i16()
                    rows.append((name, f"{kinds[eid]} dy {r.i16()} ground {props & 1}"))
            elif name == "entity_position_sync":
                eid = r.varint()
                if kinds.get(eid, "").startswith("tnt"):
                    if r.u8():
                        r.u8()
                    r.f64()
                    rows.append((name, f"{kinds[eid]} y {r.f64() - origin[1]:.5f}"))
            elif name == "add_entity_motion":       # (of the bot itself: what an explosion throws it by)
                rows.append((name, "thrown"))
            elif name == "set_entity_motion":
                eid = r.varint()
                if kinds.get(eid, "").startswith("tnt"):
                    rows.append((name, f"{kinds[eid]} vy {mc.read_lp_vec3(r)[1]:.4f}"))
            elif name == "remove_entities":
                for eid in [r.varint() for _ in range(r.varint())]:
                    if kinds.get(eid, "").startswith("tnt"):
                        rows.append((name, kinds[eid]))
            elif name == "swing_animation":
                eid = r.varint()
                row = (name, f"{'A' if eid == rec['ids']['A'] else 'B' if eid == rec['ids']['B'] else '?'} {r.d[r.i:].hex()}")
                if not rows or rows[-1] != row:   # vanilla swings twice for one click (handleUseItemOn), ours once
                    rows.append(row)
            elif name == "update_recipes":
                sets = {}
                for _ in range(r.varint()):
                    key = r.str()
                    sets[key] = sorted(r.varint() for _ in range(r.varint()))
                rows.append((name, f"{sorted(sets)} {zlib.crc32(json.dumps(sets, sort_keys=True).encode()):08x}"))
                # ...and the stonecutter's recipes, as they were written: ingredients and what each is shown as
                rows.append((name, f"{r.varint()} stonecutter recipes {zlib.crc32(r.d[r.i:]):08x}"))
            elif name == "level_event":   # a block breaking, as others see it
                rows.append((name, f"{r.i32()} at {_rel(mc.unpack_block_pos(r.u64()), origin)} data {r.i32()}"))
            elif name in ("block_entity_data", "disconnect"):
                rows.append((name, hexdata))
        exploded = any(n == "explode" for n, _ in rows)
        if blocks and not exploded:
            rows.append(("blocks", str(sorted(blocks.items()))))
        elif blocks:
            rows.append(("  (not compared)", f"{len(blocks)} blocks changed"))
        if items and not exploded:
            rows.append(("items on the ground", str(sorted(items))))
        elif items:
            rows.append(("  (not compared)", f"items on the ground: {sorted(items)}"))
        out[st["step"]] = rows
    return out


def diff(path_ref: str, path_ours: str) -> int:
    ref, ours = json.load(open(path_ref)), json.load(open(path_ours))
    different = 0
    for who in ("A", "B"):
        print(f"################ what {who} is told (left: {path_ref}, right: {path_ours})")
        left, right = _normalise(ref, who), _normalise(ours, who)
        for step in left:
            if step.startswith("vectors:"):     # (each server's own seeds: emit-enchanting)
                continue
            x, y = left[step], right.get(step, [])
            notes = [r[1] for r in x + y if r[0] == "  (not compared)"]
            x = [r for r in x if r[0] != "  (not compared)"]
            y = [r for r in y if r[0] != "  (not compared)"]
            print(f"== {step}: {'same' if x == y else 'DIFFERENT'} ({len(x)} / {len(y)} rows)")
            different += x != y
            for i in range(max(len(x), len(y)) if x != y else 0):
                lhs = x[i] if i < len(x) else ("", "")
                rhs = y[i] if i < len(y) else ("", "")
                print(f"   {lhs[0]:21s}{lhs[1][:90]:90s} {' ' if lhs == rhs else '|'} {rhs[0]:21s}{rhs[1][:90]}")
            if notes and "-v" in sys.argv:
                print("   not compared: " + "; ".join(notes)[:400])
    print(f"{different} steps differ")
    return different


def emit_enchanting(path_ref: str, out_path: str) -> None:
    """What a vanilla server's enchanting table offered and gave for the seeds it drew: the steps "vectors: <item>
    <shelves> <option>" of B. Each: the seed /data said, then the ten numbers of the menu as they stood when the item
    lay on the table, then the stack the offer made of it. (A number is sent when it changes: what B's screen holds is
    every one sent before.)"""
    rec = json.load(open(path_ref))
    out = bytearray(b"ENCHVEC1")
    cases = []
    data: dict[int, int] = {}       # B's screen: the numbers as they stand
    for st in rec["steps"]:
        vector = st["step"].startswith("vectors: ") and not st["step"].endswith(("creative", "table", "closes"))
        seed, offered, made = None, None, None
        item = shelves = option = None
        if vector:
            item, shelves, option = st["step"][len("vectors: "):].split()
        for name, hexdata in st["B"]:
            r = mc.Reader(bytes.fromhex(hexdata))
            if name == "open_screen":
                data = {}
            elif name == "system_chat" and vector and seed is None:
                said = r.nbt()      # ("[Server: Changed the block ...]" too: B is an operator)
                if isinstance(said, dict) and said.get("translate") == "commands.data.entity.query":
                    value = said["with"][1]     # NbtUtils.toPrettyComponent: the number, gold, in a text of nothing
                    seed = int(value["extra"][0]["text"] if isinstance(value, dict) else value)
            elif name == "container_set_data":
                r.varint()
                index, value = r.i16(), r.i16()
                data[index] = value
            elif name == "container_set_slot" and vector:
                r.varint(), r.varint()
                slot = r.i16()
                stack = mc.read_item(r)
                # The item enchanted (or a book made an enchanted book): what was offered stood just before.
                if slot == 0 and stack and offered is None and (stack[0] != ITEM[item] or stack[2]):
                    offered = dict(data)
                if slot == 0 and stack and stack[2]:
                    made = stack
        if not vector:
            continue
        if seed is None or made is None or offered is None:
            raise SystemExit(f"{st['step']}: no seed, no offer or no enchanted stack was recorded")
        enchantments = made[2].get("kStoredEnchantments") or made[2].get("kEnchantments") or {}
        cases.append((seed, ITEM[item], int(shelves), int(option), [offered.get(i, 0) for i in range(10)], enchantments))
    out += struct.pack("<I", len(cases))
    for seed, item, shelves, option, numbers, enchantments in cases:
        out += struct.pack("<iHBB", seed, item, shelves, option) + struct.pack("<10i", *numbers)
        out += struct.pack("<B", len(enchantments)) + b"".join(struct.pack("<HB", e, lv) for e, lv in sorted(enchantments.items()))
    Path(out_path).write_bytes(out)
    print(f"{len(cases)} enchantings, {len(out)} bytes -> {out_path}")


def main() -> int:
    if len(sys.argv) >= 3 and sys.argv[1] == "emit-enchanting":
        root = Path(__file__).resolve().parents[2]
        emit_enchanting(sys.argv[2], sys.argv[3] if len(sys.argv) > 3 else str(root / "tests" / "unit" / "data" / "enchanting.bin"))
        return 0
    if len(sys.argv) >= 4 and sys.argv[1] == "record":
        if len(sys.argv) < 7:
            raise SystemExit("record <port> <out.json> <name A> <name B> <console>: the console keeps the servers in step - compare.py has one")
        only = {w for arg in sys.argv[7:] if arg.startswith("--only=") for w in arg[7:].split(",") if w}
        record(int(sys.argv[2]), sys.argv[3], sys.argv[4], sys.argv[5], sys.argv[6], only or None)
        return 0
    if len(sys.argv) >= 4 and sys.argv[1] == "diff":   # -v: also print what is not compared
        return 1 if diff(sys.argv[2], sys.argv[3]) else 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main())
