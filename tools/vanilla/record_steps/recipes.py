# SPDX-License-Identifier: GPL-3.0-or-later
"""The recipe book: every recipe as a client is shown it, /recipe, a recipe laid into each kind of grid, what is made and so learnt, the
knowledge book, the rule limited_crafting.

What somebody holds teaches it recipes too (the advancements of recipes/...), which is not what is asked here: a step looks at the recipes
it is about (`about`). The numbers of the displays and of their groups are each server's own: a display stands as what it shows, a group as
how many share it."""
import json
import struct

import mcproto as mc

PARTS = {"recipe_table", "recipe_command", "recipe_place", "recipe_made", "knowledge_book", "limited_crafting"}

PICKUP, QUICK_MOVE = 0, 1       # ContainerInput


def makes(entry: dict) -> str:
    """What a display makes, as a name a step can say."""
    result = entry["recipe"]["result"]
    item = result.get("item")
    return f"{entry['recipe']['type'].removeprefix('minecraft:')} {item[0]}*{item[1]}" if isinstance(item, tuple) else json.dumps(result, sort_keys=True)


def told(c, mark: int, before: dict, about=None) -> list:
    """The packets of the book since then: what came into it (as what, with a toast or not, as new or not), what went."""
    out = []
    for p in c.book_packets[mark:]:
        added = sorted((makes(e), e["notify"], e["highlight"]) for e in p["added"].values() if about is None or makes(e) in about)
        removed = sorted(makes(before[n]) for n in p["removed"] if n in before and (about is None or makes(before[n]) in about))
        if added or removed:
            out.append({"replace": p["replace"], "added": added, "removed": removed})
        before = {**({} if p["replace"] else before), **p["added"]}
    return out


def lies(c) -> dict:
    """What lies in the menu that is open, or in its own, and on the cursor."""
    slots = c.window["slots"] if c.window else c.slots
    return {"slots": {i: s for i, s in enumerate(slots) if s is not None}, "cursor": c.cursor}


def display(c, item: str, kind: str, count: int = 1) -> int:
    """The display of its book that makes this, as `kind` shows it."""
    want = f"{kind} {mc.ITEM[item]}*{count}"
    found = [n for n, e in c.book.items() if makes(e) == want]
    assert len(found) == 1, (item, kind, found)
    return found[0]


class Hands:
    """What client `c` does, and what comes of it."""

    def __init__(self, p, c):
        self.p, self.c, self.seq = p, c, 100

    def fill(self, *stacks: str) -> None:
        """Its inventory is these, from the first slot behind the hotbar on, and nothing else."""
        self.p.console(f"clear {self.c.name}")
        for i, stack in enumerate(stacks):
            self.p.console(f"item replace entity {self.c.name} inventory.{i} with {stack}")
        self.p.run(2)

    def opens(self, at: tuple) -> None:
        self.seq += 1
        self.c.send("set_carried_item", struct.pack(">h", 8))
        self.c.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*at) + mc.varint(1) + struct.pack(">fff", 0.5, 1.0, 0.5) + b"\x00\x00" + mc.varint(self.seq))
        self.p.run(2)
        assert self.c.window, "no menu opened"

    def shuts(self) -> None:
        if self.c.window:
            self.c.send("container_close", mc.varint(self.c.window["id"]))
            self.c.window = None
            self.c.cursor = None
            self.p.run(2)

    def click(self, slot: int, button: int = 0, kind: int = PICKUP) -> None:
        body = mc.varint(self.c.window["id"] if self.c.window else 0) + mc.varint(self.c.state_id) + struct.pack(">hb", slot, button) + mc.varint(kind)
        self.c.send("container_click", body + mc.varint(0) + mc.hashed_stack(None))
        self.p.run(2)

    def places(self, number: int, all: bool = False) -> dict:
        ghosts = len(self.c.ghosts)
        self.c.place_recipe(number, all)
        self.p.run(2)
        return lies(self.c) | {"ghosts": [shown for _, shown in self.c.ghosts[ghosts:]]}

    def uses(self, slot: int) -> None:
        self.seq += 1
        self.c.send("set_carried_item", struct.pack(">h", slot))
        self.c.send("use_item", mc.varint(0) + mc.varint(self.seq) + struct.pack(">ff", 0.0, 0.0))
        self.p.run(2)


def table(p) -> list:
    """All there is, given at once: each display with what its client reads of it."""
    p.console("recipe take @a *")
    p.sync()
    mark = len(p.b.book_packets)
    p.console(f"recipe give {p.b.name} *")
    p.sync()
    (packet,) = p.b.book_packets[mark:]
    groups = [e["group"] for e in packet["added"].values()]
    rows: dict[str, list] = {}
    for e in packet["added"].values():
        rows.setdefault(e["category"], []).append(e | {"group": e["group"] is not None and groups.count(e["group"])})
    out = [("how many there are", {"displays": len(packet["added"]), "groups": len(set(groups) - {None}), "replace": packet["replace"]})]
    for category, entries in sorted(rows.items()):
        out.append((category, {str(i): e for i, e in enumerate(sorted(entries, key=lambda e: json.dumps(e, sort_keys=True, default=str)))}))
    return out


def command(p) -> list:
    out = []

    def says(name: str, line: str, who=None) -> None:
        marks = {c.name: (c, len(c.book_packets), dict(c.book)) for c in (p.a, p.b)}
        answer = p.said(who or p.a, line)
        out.append((name, {"said": answer, **{name: told(*it) if "*" not in line else [(len(q["added"]), len(q["removed"])) for q in it[0].book_packets[it[1]:]]
                                              for name, it in marks.items()}}))

    p.console("recipe take @a *")
    p.sync()
    says("take all of who knows none", "recipe take @a *")
    says("one, to two", "recipe give @a minecraft:stick")
    says("...to who knows it", f"recipe give {p.b.name} stick")
    says("...taken of one", f"recipe take {p.b.name} stick")
    says("...taken of two, of whom one has it", "recipe take @a stick")
    says("one that is shown in eight ways", "recipe give @s map_cloning")
    says("...taken", "recipe take @s map_cloning")
    says("one that asks for no toast", "recipe give @s crafting_table")
    says("one that there is not", "recipe give @s no_such_thing")
    says("a special one", "recipe give @s repair_item")
    says("nobody", "recipe give @a[name=nobody] stick")
    says("no recipe", "recipe give @s")
    says("by who may not", "recipe give @s stick", who=p.b)
    says("all, to two", "recipe give @a *")
    says("all, of two", "recipe take @a *")
    for typed in ("minecraft:oak_b", "firework_r", "map_", "minecraft:repair"):
        mark = len(p.a.log)
        p.a.send("command_suggestion", mc.varint(7) + mc.mc_str(f"/recipe give @s {typed}"))
        p.sync()
        answers = []
        for name, raw in p.a.log[mark:]:
            if name == "command_suggestions":
                r = mc.Reader(bytes.fromhex(raw))
                r.varint()
                answers.append((r.varint(), r.varint(), [(r.str(), r.bool())[0] for _ in range(r.varint())]))
        out.append((f"suggested for {typed}", {"answers": answers}))
    return out


def place(p) -> list:
    out = []
    c, h = p.b, Hands(p, p.b)
    grid, furnace = p.at(0, 0, 1), p.at(0, 0, -1)
    p.console(f"setblock {p.w(0, 0, 1)} crafting_table")
    p.console(f"setblock {p.w(0, 0, -1)} furnace{{Items:[{{Slot:0b,id:\"minecraft:cobblestone\",count:3}},{{Slot:2b,id:\"minecraft:stone\",count:2}}]}}")
    p.console(f"recipe give {c.name} *")
    p.console(f"gamemode survival {c.name}")
    stick, bread, torch = display(c, "kStick", "crafting_shaped", 4), display(c, "kBread", "crafting_shaped"), display(c, "kTorch", "crafting_shaped", 4)

    h.fill("oak_planks 7", "dirt 2")
    h.opens(grid)
    for name, number, all in (("one", stick, False), ("one more", stick, False), ("all", stick, True), ("no more there is", stick, False),
                              ("...nor of all", stick, True), ("one with nothing for it", torch, False), ("...another", bread, True)):
        out.append((f"the table: {name}", h.places(number, all)))
    h.shuts()

    # What is laid across, what has no pattern, what is nine of one and one of another, what stacks to sixteen.
    for name, stacks, item, kind, count, all in (
            ("a row", ("wheat 5",), "kBread", "crafting_shaped", 1, True), ("without a pattern", ("ender_pearl 16", "ender_pearl 16", "blaze_powder 40"), "kEnderEye", "crafting_shapeless", 1, True),
            ("nine", ("arrow 30", 'lingering_potion[potion_contents="minecraft:poison"]'), "kTippedArrow", "crafting_shaped", 8, False),
            ("a transmuted one", ("bundle", "black_dye 3"), "kBlackBundle", "crafting_shapeless", 1, False),
            ("a worn one is none", ("bow[damage=5]", "cobblestone 7", "redstone"), "kDispenser", "crafting_shaped", 1, False),
            ("...beside a whole one", ("bow[damage=5]", "cobblestone 7", "redstone", "bow"), "kDispenser", "crafting_shaped", 1, False),
            ("a named one is none", ("oak_planks[custom_name=\"x\"] 8",), "kStick", "crafting_shaped", 4, False),
            ("one with another component", ("oak_planks[repair_cost=3] 8",), "kStick", "crafting_shaped", 4, False)):
        h.fill(*stacks)
        h.opens(grid)
        if item == "kTippedArrow":
            number = next(n for n, e in c.book.items() if e["recipe"]["result"]["type"] == "minecraft:with_any_potion")
        else:
            number = display(c, item, kind, count)
        out.append((f"the table: {name}", h.places(number, all)))
        h.shuts()

    # An inventory with no room for what lies in the grid.
    h.fill(*["oak_planks 64"] * 27)
    for i in range(9):
        p.console(f"item replace entity {c.name} hotbar.{i} with {'dirt 3' if i == 0 else 'oak_planks 64'}")
    p.run(2)
    h.opens(grid)
    h.click(37)                                         # the dirt, into the grid, and planks where it was
    h.click(1)
    p.console(f"item replace entity {c.name} hotbar.0 with oak_planks 64")
    p.run(2)
    out.append(("no room", h.places(stick)))
    p.console(f"gamemode creative {c.name}")
    out.append(("no room, and it does not matter", h.places(stick)))
    h.shuts()
    p.console("kill @e[type=item]")
    p.console(f"gamemode survival {c.name}")

    h.fill("oak_planks 3", "wheat 4")
    out.append(("its own grid", h.places(stick)))
    out.append(("its own grid, one more", h.places(stick)))
    out.append(("its own grid, what is wider than it", h.places(bread)))
    h.fill("iron_ore 4", "coal 2")
    h.opens(furnace)
    smelted = next(n for n, e in c.book.items() if e["category"] == "minecraft:furnace_misc" and e["ingredients"] == [[mc.ITEM["kIronOre"]]])
    out.append(("a furnace", h.places(smelted)))
    out.append(("a furnace, all", h.places(smelted, True)))
    out.append(("a furnace, what there is none of", h.places(display(c, "kGlass", "furnace"))))
    h.shuts()
    return out


def made(p) -> list:
    """What is made is learnt."""
    out = []
    c, h = p.b, Hands(p, p.b)
    about = {f"crafting_shaped {mc.ITEM['kStick']}*4", f"crafting_shaped {mc.ITEM['kCraftingTable']}*1", f"furnace {mc.ITEM['kStone']}*1",
             f"stonecutter {mc.ITEM['kStoneSlab']}*2", f"smithing {mc.ITEM['kNetheriteSword']}*1"}
    p.console("recipe take @a *")
    p.console(f"clear {c.name}")
    p.sync()

    def does(name: str, what) -> None:
        mark, before = len(c.book_packets), dict(c.book)
        what()
        out.append((name, {"told": told(c, mark, before, about), **lies(c)}))

    def creative(slot: int, item: str, count: int) -> None:
        c.send("set_creative_mode_slot", struct.pack(">h", slot) + mc.item_stack(mc.ITEM[item], count))

    def planks(count: int, *slots: int) -> None:
        for slot in slots:
            creative(slot, "kOakPlanks", count)
        p.run(2)

    planks(3, 1, 3)
    does("a stick is made", lambda: h.click(0))
    does("...and once more", lambda: h.click(0))
    does("...put down", lambda: h.click(9))
    planks(1, 1, 2, 3, 4)
    does("a crafting table is made, with a shift", lambda: h.click(0, 0, QUICK_MOVE))
    for dz, block in ((1, "stonecutter"), (-1, "smithing_table"), (2, 'furnace{RecipesUsed:{"minecraft:stone":2},Items:[{Slot:2b,id:"minecraft:stone",count:2}]}')):
        p.console(f"setblock {p.w(0, 0, dz)} {block}")
    h.fill("stone 2")
    h.opens(p.at(0, 0, 1))
    h.click(2, 0, QUICK_MOVE)
    slabs = next(i for i, (_, result) in enumerate([r for r in c.stonecutter_list if isinstance(r[0], list) and mc.ITEM["kStone"] in r[0]]) if result[:2] == (mc.ITEM["kStoneSlab"], 2))
    c.send("container_button_click", mc.varint(c.window["id"]) + mc.varint(slabs))
    p.run(2)
    does("a slab is cut", lambda: h.click(1))
    h.shuts()
    h.fill("netherite_upgrade_smithing_template", "diamond_sword[damage=7]", "netherite_ingot")
    h.opens(p.at(0, 0, -1))
    for slot in (4, 5, 6):
        h.click(slot, 0, QUICK_MOVE)
    does("a sword is forged", lambda: h.click(3))
    h.shuts()
    h.fill()
    h.opens(p.at(0, 0, 2))
    does("a stone is taken out of a furnace", lambda: h.click(2, 1))
    h.shuts()
    return out


def books(p) -> list:
    out = []
    c, h = p.b, Hands(p, p.b)
    about = {f"crafting_shaped {mc.ITEM['kTorch']}*4", f"crafting_shaped {mc.ITEM['kLadder']}*3", f"crafting_shaped {mc.ITEM['kBucket']}*1"}
    p.console("recipe take @a *")

    def reads(name: str, recipes: str | None) -> None:
        h.fill()
        p.console(f"item replace entity {c.name} hotbar.2 with knowledge_book" + (f"[recipes={recipes}]" if recipes is not None else ""))
        p.run(2)
        mark, before, seen = len(c.book_packets), dict(c.book), len(p.a.entity_log)
        h.uses(2)
        out.append((name, {"told": told(c, mark, before, about), **lies(c), "arm": sum(e[0] == "swing_animation" and e[1] == c.entity_id for e in p.a.entity_log[seen:])}))

    reads("who has infinite materials", '["minecraft:torch"]')
    p.console(f"gamemode survival {c.name}")
    reads("two recipes, of which it knows one", '["minecraft:ladder","minecraft:torch"]')
    reads("none that is new", '["minecraft:ladder","minecraft:torch"]')
    reads("one that there is not behind one that there is", '["minecraft:bucket","minecraft:no_such_thing"]')
    reads("a special one", '["minecraft:repair_item"]')
    reads("none", "[]")
    reads("a book as it is made", None)
    return out


def limited(p) -> list:
    out = []
    c, h = p.b, Hands(p, p.b)
    p.console("recipe take @a *")

    def rule(value: str) -> None:
        marks = [(who, len(who.log)) for who in (p.a, p.b)]
        said = p.said(p.a, f"gamerule limited_crafting {value}")
        out.append((f"{value} is told", {"said": said, "events": [[raw for name, raw in who.log[mark:] if name == "game_event"] for who, mark in marks]}))

    def grid(name: str, *cells: tuple) -> None:
        for slot in (1, 2, 3, 4):
            item, count, more = next(((i, n, m) for s, i, n, m in cells if s == slot), ("kStone", 0, None))
            c.send("set_creative_mode_slot", struct.pack(">h", slot) + mc.item_stack(mc.ITEM[item], count, more))
        p.run(2)
        out.append((name, {"grid": c.slots[:5]}))

    sticks = ((1, "kOakPlanks", 1, None), (3, "kOakPlanks", 1, None))
    try:
        rule("true")
        h.fill()
        grid("a recipe it does not know", *sticks)
        p.console(f"recipe give {c.name} stick")
        p.run(2)
        out.append(("...learnt while it lies there", {"grid": c.slots[:5]}))
        grid("...and laid anew", *sticks)
        grid("a special one", *((slot, "kIronPickaxe", 1, {"kDamage": mc.varint(100)}) for slot in (1, 2)))
        rule("false")
        grid("one it does not know, and all may be made", *((slot, "kOakPlanks", 1, None) for slot in (1, 2, 3, 4)))
    finally:
        p.console("gamerule limited_crafting false")
    grid("nothing")
    return out


def record(p) -> dict:
    asked = {"recipe_table": table, "recipe_command": command, "recipe_place": place, "recipe_made": made, "knowledge_book": books,
             "limited_crafting": limited}
    out = {}
    for part, plays in asked.items():
        if p.only and part not in p.only:
            continue
        for c in (p.a, p.b):
            p.console(f"gamemode creative {c.name}")
        out[part] = plays(p)
    return out
