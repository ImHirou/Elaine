# SPDX-License-Identifier: GPL-3.0-or-later
"""The recipes of a data pack (docs/conventions/data-packs.md, "Recipes"): one of each serializer, as a client is shown it and as it is made, one that
takes the place of the jar's, a filter over one, tags that hold several - before a /reload, after another and with the pack off - and what is no recipe.

A grid is a crafter's: what it makes lies in its menu, whatever the recipe is, and its nine stacks are a tag. The packs are written as packs.py
writes them, one for each part: a pack that a part has switched off is off for the next one too. The number a display goes by is compared here, where recipes.py
leaves it out: both servers number all there are in the order of the files' names."""
import json
import shutil
import time

import mcproto as mc

from . import packs, recipes

PARTS = {"pack_recipes_shown", "pack_recipes_made", "pack_recipes_reload", "pack_recipes_wrong"}
RESULT = 45         # CrafterMenu: the slot that shows what it makes


def pack() -> dict:
    """One of each serializer (RecipeSerializers), and some for what a class does with a field."""
    named = {"minecraft:custom_name": {"text": "Made", "color": "red"}, "minecraft:repair_cost": 4}
    shapeless = lambda result, *of, **more: {"type": "minecraft:crafting_shapeless", "ingredients": list(of), "result": result, **more}     # noqa: E731
    return {
        "x:shaped": {"type": "crafting_shaped", "pattern": ["   ", " ab", " a "], "key": {"a": "dirt", "b": ["stone", "granite"]}, "category": "redstone", "group": "g",
                     "result": {"id": "diamond", "count": 3, "components": named}},
        "x:shapeless": shapeless("emerald", "#planks", "#logs", ["dirt", "sand"], show_notification=False, group="g", category="building"),
        "x:nine": shapeless({"id": "emerald", "count": 64}, *["dirt"] * 9),
        "x:too_many": shapeless({"id": "diamond_sword", "count": 2}, "clay_ball"),
        "x:transmute": {"type": "crafting_transmute", "input": ["bow", "crossbow"], "material": "dirt", "material_count": {"min": 2, "max": 4}, "result": {"count": 2, "components": {
            "minecraft:max_stack_size": 16, "!minecraft:max_damage": {}}}, "add_material_count_to_result": True},
        "x:itself": {"type": "crafting_transmute", "input": "bow", "material": "sand", "result": {"components": {"minecraft:repair_cost": 4}}},
        "x:dye": {"type": "crafting_dye", "target": ["cobblestone", "leather_boots"], "dye": "#dyes", "result": {"id": "leather_boots", "components": named}},
        "x:imbue": {"type": "crafting_imbue", "source": "potion", "material": "stick", "result": {"id": "honey_bottle", "count": 5}},
        "x:pot": {"type": "crafting_decorated_pot", "back": "sand", "left": "sand", "right": "gravel", "front": "sand", "result": {"id": "brick", "count": 3}},
        "x:book": {"type": "crafting_special_bookcloning", "source": "written_book", "material": "dirt", "allowed_generations": {"min": 1, "max": 2}, "result": {"id": "written_book", "count": 2}},
        "x:map": {"type": "crafting_special_mapextending", "map": "filled_map", "material": "dirt", "result": {}},
        "x:rocket": {"type": "crafting_special_firework_rocket", "shell": "dirt", "fuel": "sand", "star": "gravel", "result": {"id": "brick", "components": {"minecraft:repair_cost": 4}}},
        "x:rocket_own": {"type": "crafting_special_firework_rocket", "shell": "mud", "fuel": "sand", "star": "gravel", "result": {"id": "brick", "components": {"minecraft:fireworks": {"flight_duration": 9}}}},
        "x:star": {"type": "crafting_special_firework_star", "shapes": {"burst": ["gold_nugget", "flint"], "star": ["gold_nugget", "clay_ball"]}, "trail": "apple", "twinkle": "bone", "fuel": "sand",
                   "dye": "#dyes", "result": "brick"},
        "x:fade": {"type": "crafting_special_firework_star_fade", "target": "brick", "dye": "#dyes", "result": "nether_brick"},
        "x:banner": {"type": "crafting_special_bannerduplicate", "banner": "#banners", "result": "brick"},
        "x:shield": {"type": "crafting_special_shielddecoration", "banner": "#banners", "target": "stick", "result": "brick"},
        "x:melt": {"type": "smelting", "ingredient": "dirt", "cookingtime": 7, "experience": 2.5, "category": "blocks", "result": {"id": "brick", "count": 2, "components": named}},
        "x:melt_at_once": {"type": "smelting", "ingredient": "mud", "cookingtime": -3, "result": "glass"},
        "x:melt_nothing": {"type": "smelting", "ingredient": "clay_ball", "cookingtime": 7, "result": {"id": "diamond_sword", "count": 2}},
        "x:blast": {"type": "blasting", "ingredient": "dirt", "cookingtime": 7, "category": "food", "result": "stick"},
        "x:smoke": {"type": "smoking", "ingredient": "dirt", "cookingtime": 7, "result": "apple"},
        "x:camp": {"type": "campfire_cooking", "ingredient": "dirt", "cookingtime": 7, "result": "bone"},
        "x:cut": {"type": "stonecutting", "ingredient": "#logs", "result": {"id": "stick", "count": 9, "components": named}},
        "x:cut_stone": {"type": "stonecutting", "ingredient": "stone", "result": "dirt"},
        "x:forge": {"type": "smithing_transform", "base": "stone_sword", "result": {"id": "stick", "count": 2, "components": named}},
        "x:forge_with": {"type": "smithing_transform", "template": "dirt", "base": "stone_sword", "addition": "#planks", "result": "blaze_rod"},
        "x:trim": {"type": "smithing_trim", "template": "stick", "base": "leather_boots", "addition": "amethyst_shard", "pattern": "coast"},
        "x:brew": {"type": "brewing", "input": {"item": "honey_bottle"}, "reagent": {"item": "potion", "potion_contents": {"potions": ["swiftness", "strength"]}}, "output": {"id": "stick", "count": 2}},
        "x:brew_effect": {"type": "brewing", "input": {"item": "honey_bottle"}, "reagent": {"item": "potion", "potion_contents": {"effects": {"contains": [{"minecraft:speed": {}}]}}}, "output": "bone"},
        "x:brew_asks": {"type": "brewing", "input": {"item": "honey_bottle", "potion_contents": {}}, "reagent": {"item": "potion"}, "output": "apple"},
        "minecraft:stick": shapeless({"id": "stick", "count": 9}, "bone"),
    }


def write(name: str, what: dict, filtered: list | None = None) -> None:
    """The pack is these recipes and nothing else."""
    shutil.rmtree(packs.packs_folder() / name, ignore_errors=True)
    meta = {"pack": {"description": f"pack {name}", **packs.META}} | ({"filter": {"block": [{"path": path} for path in filtered]}} if filtered else {})
    packs.write(name, {f"data/{of.split(':')[0]}/recipe/{of.split(':')[1]}.json": of_it for of, of_it in what.items()}, meta)


def anew(p, name: str) -> None:
    """The packs are read, and what they hold is taken, that one among them: with one mistake in the pack both servers would keep what they had - and
    one that was switched off once stays off -, and both would agree on all."""
    mark = len(p.a.chat)
    packs.anew(p)
    assert not [m for m in p.a.said(mark) if "commands.reload.failure" in json.dumps(m)], "the pack was not taken"
    assert f"file/{name}" in json.dumps(packs.told(p, "datapack list enabled")), f"{name} is not on"
    for _ in range(4):      # (here a client is told a loop or two later)
        p.sync()


def grids(p, h, cells: dict) -> list:
    """What each of these grids makes: {name: nine stacks at the most, as SNBT without their slots}."""
    out, at = [], p.w(0, 0, 1)
    for name, stacks in cells.items():
        items = ",".join(f"{{Slot:{i}b,{of if ':' in of else f'id:{of},count:1'}}}" for i, of in enumerate(stacks) if of)
        p.console(f"setblock {at} air")
        p.console(f"setblock {at} crafter{{Items:[{items}]}}")
        h.opens(p.at(0, 0, 1))
        out.append((name, {"made": h.c.window["slots"][RESULT]}))
        h.shuts()
    p.console(f"setblock {at} air")
    return out


def block(p, at: tuple, path: str) -> list:
    return packs.told(p, "data get block %d %d %d %s" % (*p.at(*at), path))


def shown(p) -> list:
    """All there is, and the pack's one by one: each with its number, its group and where it stands in the book."""
    out = p.steps("pack_recipes_shown")
    write("recipes_shown", pack())
    anew(p, "recipes_shown")
    c = p.b
    p.console("recipe take @a *")
    p.sync()
    mark = len(c.book_packets)
    p.console(f"recipe give {c.name} *")
    p.sync()
    book = {n: e for packet in c.book_packets[mark:] for n, e in packet["added"].items()}
    out.append(("how many there are", {"displays": len(book), "last": max(book)}))
    # The jar's as well: their numbers and groups go by what stands ahead of them.
    for lot in range(0, max(book) + 1, 100):
        out.append((f"from {lot} on", {str(n): book[n] for n in range(lot, lot + 100) if n in book}))
    out.append(("what goes where", {name: sorted(of) for name, of in c.recipe_sets.items()}))
    out.append(("what is cut", {"it": c.stonecutter_list}))
    for line in ("recipe give @s x:shaped", "recipe give @s x:pot", "recipe give @s x:brew", "recipe take @s x:transmute", "recipe give @s x:none"):
        out.append((line, {"said": packs.told(p, line)}))
    packs.off(p, "recipes_shown")
    return out


def made(p) -> list:
    out = p.steps("pack_recipes_made")
    write("recipes_made", pack())
    anew(p, "recipes_made")
    h = recipes.Hands(p, p.b)
    s, d, sand, dye = "stick", "dirt", "sand", "red_dye"
    potion = 'id:potion,count:1,components:{"minecraft:potion_contents":{potion:"minecraft:%s"}}'
    banner = 'id:red_banner,count:1,components:{"minecraft:banner_patterns":[{pattern:"minecraft:creeper",color:"blue"}]}'
    book = 'id:written_book,count:1,components:{"minecraft:written_book_content":{title:"t",author:"a",generation:%d}}'
    star = 'id:gravel,count:1,components:{"minecraft:firework_explosion":{shape:"star",colors:[I;1,2]}}'
    worn = lambda item, of="": f"id:{item},count:1,components:{{\"minecraft:damage\":5{of}}}"       # noqa: E731
    out += grids(p, h, {
        "shaped": (d, "stone", None, d), "...of the other": (None, None, None, None, d, "granite", None, d), "...mirrored": ("stone", d, None, None, d), "...upside down": (d, None, None, d, "stone"),
        "shapeless": ("oak_log", d, "oak_planks"), "...in another order": (sand, "birch_planks", None, None, None, None, None, None, "oak_wood"), "...one short": ("oak_log", d),
        "nine": (d,) * 9, "more than a stack may be": ("clay_ball",),
        "transmuted by two": (worn("bow"), d, d), "...by four": (d, d, "crossbow", d, d), "...by one": ("bow", d), "...by five": ("bow", d, d, d, d, d),
        "what would be itself": ("bow", sand), "...and is": ('id:bow,count:1,components:{"minecraft:repair_cost":4}', sand),
        "dyed": ("cobblestone", dye, "blue_dye"), "...what has a colour": ('id:leather_boots,count:1,components:{"minecraft:dyed_color":255}', dye),
        "imbued": (s, s, s, s, potion % "strength", s, s, s, s), "a pot": (None, sand, None, sand, None, "gravel", None, sand), "...of the wrong sides": (None, sand, None, "gravel", None, sand, None, sand),
        "an original book": (book % 0, d), "a copy": (book % 1, d, d), "a copy of a copy": (book % 2, d),
        "a rocket": (d, sand, sand, star), "...of more than three": (d, sand, sand, sand, sand), "...that says itself how far": ("mud", sand),
        "a star of what two shapes take": (sand, dye, "gold_nugget"), "...of the first": (sand, dye, "flint"), "...of the second": (sand, dye, "clay_ball"), "...of two": (sand, dye, "flint", "clay_ball"),
        "...with a trail": (sand, dye, "apple", "bone"), "a star that fades": ("brick", dye), "a banner again": (banner, "red_banner"), "a shield": (banner, s),
        "repaired": (worn("bow"), worn("bow")), "a stick, of planks": ("oak_planks", None, None, "oak_planks"), "...of a bone": ("bone",)})

    # The cookers: seven ticks a piece, one that takes no time, one that comes to nothing.
    fuel = '{Slot:1b,id:coal,count:2}'
    for name, kind, item in (("a furnace", "furnace", d), ("...at once", "furnace", "mud"), ("...to nothing", "furnace", "clay_ball"), ("a blast furnace", "blast_furnace", d), ("a smoker", "smoker", d)):
        p.console(f"setblock {p.w(0, 0, 1)} air")
        p.console(f"setblock {p.w(0, 0, 1)} {kind}{{Items:[{fuel}]}}")
        p.console(f"item replace block {p.w(0, 0, 1)} container.0 with {item} 5")
        p.run(15)
        out.append((name, {what: block(p, (0, 0, 1), what) for what in ("Items", "RecipesUsed", "cooking_total_time", "cooking_time_spent", "lit_time_remaining")}))
    p.console(f"setblock {p.w(0, 0, 1)} campfire[lit=true]{{Items:[{{Slot:1b,id:dirt,count:1}}],CookingTimes:[I;0,0,0,0],CookingTotalTimes:[I;0,7,0,0]}}")
    p.run(6)
    out.append(("a campfire", {"Items": block(p, (0, 0, 1), "Items")}))
    p.run(2)
    out.append(("...done", {"Items": block(p, (0, 0, 1), "Items")}))
    p.console("kill @e[type=item]")

    # A stonecutter: which buttons there are for what lies in it, and what each cuts.
    p.console(f"setblock {p.w(0, 0, 1)} stonecutter")
    for item in ("oak_log", "stone"):
        h.fill(f"{item} 2")
        h.opens(p.at(0, 0, 1))
        h.click(2, 0, recipes.QUICK_MOVE)
        lies = h.c.window["slots"]
        cuts = []
        for button in range(40):
            h.c.send("container_button_click", mc.varint(h.c.window["id"]) + mc.varint(button))
            p.run(1)
            cuts.append(lies[1])
        out.append((f"what is cut of {item}", {"it": [cut for i, cut in enumerate(cuts) if i == 0 or cut != cuts[i - 1]]}))
        h.shuts()

    # A smithing table: each of the three slots, by what takes it.
    p.console(f"setblock {p.w(0, 0, 1)} smithing_table")
    for name, stacks in (("forged of one", ("stone_sword[damage=3]",)), ("...of three", ("dirt", "stone_sword", "oak_planks")), ("...of what is not enough", ("dirt", "stone_sword")),
                         ("trimmed", ("stick", "leather_boots", "amethyst_shard"))):
        h.fill(*stacks)
        h.opens(p.at(0, 0, 1))
        for i in range(len(stacks)):
            h.click(4 + i, 0, recipes.QUICK_MOVE)
        out.append((name, {"slots": h.c.window["slots"][:4]}))
        h.shuts()

    # A brewing stand, of four hundred ticks.
    for name, reagent in (("brewed by its potion", potion % "strength"), ("...by its effect", potion % "long_swiftness"), ("...by neither", potion % "water")):
        plain, held = "id:honey_bottle,count:1", 'id:honey_bottle,count:1,components:{"minecraft:potion_contents":{potion:"minecraft:water"}}'
        p.console(f"setblock {p.w(0, 0, 1)} air")
        p.console(f"setblock {p.w(0, 0, 1)} brewing_stand{{Fuel:3,Items:[{{Slot:0b,{plain}}},{{Slot:1b,{held}}},{{Slot:3b,{reagent}}}]}}")
        p.run(402)
        out.append((name, {"Items": block(p, (0, 0, 1), "Items")}))
    p.console(f"setblock {p.w(0, 0, 1)} air")
    p.console("kill @e[type=item]")
    packs.off(p, "recipes_made")
    return out


def reload(p) -> list:
    """A pack changes, and goes: what the book has then, what is known, what is made, and a furnace that is in the middle of it."""
    out = p.steps("pack_recipes_reload")
    c, h = p.b, recipes.Hands(p, p.b)
    p.console("recipe take @a *")
    write("recipes_reload", pack())
    anew(p, "recipes_reload")
    for name in ("x:shaped", "x:nine", "stick", "torch"):
        p.console(f"recipe give {c.name} {name}")
    p.sync()

    def is_told(name: str, what) -> None:
        mark, toasts, furnace = len(c.book_packets), len(c.toasts), sorted(c.recipe_sets["minecraft:furnace_input"])
        what()
        packets = [q for q in c.book_packets[mark:] if q["replace"]]
        out.append((name, {"book": packets[-1:], "toasts": len(c.toasts) - toasts, "cooked": [i for i in sorted(c.recipe_sets["minecraft:furnace_input"]) if i not in furnace],
                           "cut": len(c.stonecutter_list)}))

    p.console(f"setblock {p.w(0, 0, 2)} furnace{{Items:[{{Slot:1b,id:coal,count:2}}]}}")
    p.console(f"item replace block {p.w(0, 0, 2)} container.0 with dirt 5")
    p.run(10)
    out.append(("a furnace in the middle", {what: block(p, (0, 0, 2), what) for what in ("Items", "RecipesUsed", "cooking_time_spent")}))
    fewer = {name: of for name, of in pack().items() if name not in ("x:nine", "x:melt", "minecraft:stick")}
    fewer["x:shaped"] = fewer["x:shaped"] | {"result": "gold_ingot"}
    fewer["a:first"] = {"type": "crafting_shapeless", "ingredients": ["mud"], "result": "clay"}

    def change() -> None:
        write("recipes_reload", fewer)
        anew(p, "recipes_reload")
    is_told("others", change)
    p.run(10)
    out.append(("...its recipe is gone", {what: block(p, (0, 0, 2), what) for what in ("Items", "RecipesUsed", "cooking_time_spent")}))
    out += [(f"others: {name}", facts) for name, facts in grids(p, h, {"shaped": ("dirt", "stone", None, "dirt"), "nine": ("dirt",) * 9, "a stick, of planks": ("oak_planks", None, None, "oak_planks"),
                                                                       "...of a bone": ("bone",), "what is new": ("mud",)})]
    out.append(("one that is gone", {"said": packs.told(p, "recipe give @s x:nine")}))

    def filtered() -> None:     # (its advancement as well, which names it: else "Unbound values in registry", and the reload fails)
        write("recipes_filter", {}, [r"^recipe/torch\.json", r"^advancement/recipes/decorations/torch\.json"])
        anew(p, "recipes_filter")
    is_told("a filter over the torch", filtered)
    out.append(("...which is none", {"said": packs.told(p, "recipe give @s torch")}))
    is_told("both off", lambda: packs.off(p, "recipes_reload", "recipes_filter") or [p.sync() for _ in range(4)])
    write("recipes_reload", pack())

    def on() -> None:
        packs.told(p, 'datapack enable "file/recipes_reload"')
        anew(p, "recipes_reload")
    is_told("as it was", on)
    p.console(f"setblock {p.w(0, 0, 2)} air")
    p.console("kill @e[type=item]")
    packs.off(p, "recipes_reload")
    return out


def wrong(p) -> list:
    """What looks wrong and is taken, all of it in one pack; and files that are no recipe, each by itself: the reload fails. (Every mistake there is
    lies in tests/unit/packs/recipes_test.cpp, held to what a vanilla server said of each when all of them were in one pack: 2026-12-27. Here each
    costs a reload.)"""
    out = p.steps("pack_recipes_wrong")
    of = pack()

    def changed(name: str, **fields) -> dict:
        return {key: value for key, value in (of[name] | fields).items() if value is not None}
    write("wrong", {
        "x:more": changed("x:shaped", more=3), "x:twice": changed("x:nine", ingredients=[["dirt", "dirt"], "mud"]), "x:half": changed("x:nine", ingredients=["mud"], result={"id": "stick", "count": 2.5}),
        "x:shapes": changed("x:star", shapes={}, fuel="mud"), "x:time": changed("x:melt", ingredient="mud", cookingtime=7.9, experience=1e39),
        "x:potion": changed("x:brew", reagent={"item": "potion", "potion_contents": {"potions": []}})})
    anew(p, "wrong")
    h = recipes.Hands(p, p.b)
    out += [(f"taken: {name}", facts) for name, facts in grids(p, h, {"a field it does not know": ("dirt", "stone", None, "dirt"), "one that is listed twice": ("dirt", "mud"), "a count of 2.5": ("mud",),
                                                                       "a star of no shape": ("mud", "red_dye"), "...of one": ("mud", "red_dye", "flint")})]
    p.console("recipe take @a *")
    p.console(f"recipe give {p.b.name} x:time")
    p.sync()
    out.append(("taken: a time of 7.9, and experience beyond a float", {"book": [e for e in p.b.book.values() if e["ingredients"] == [[mc.ITEM["kMud"]]]]}))
    for name, what in {
            "no type": {}, "a tag there is not": changed("x:nine", ingredients=["#x:none"]), "a toast of 1": changed("x:nine", show_notification=1),
            "a component there is not": changed("x:nine", result={"id": "stick", "components": {"x:none": 1}}), "two of the material and more": changed("x:transmute", material_count={"min": 2}),
            "a second repair_item": {"type": "crafting_special_repairitem"}}.items():
        write("wrong", {"x:it": what})
        # (Whether there is a second answer is what is asked: a line about packs is answered behind it.)
        mark = len(p.a.chat)
        packs.told(p, "reload")
        packs.told(p, "datapack list available")
        for _ in range(400):
            if "datapack.list.available" in json.dumps(p.a.said(mark)):
                break
            p.sync()
        out.append((name, {"said": [m for m in p.a.said(mark) if not packs._of_console(m)]}))
        # A vanilla server that stands still for a reload is behind by that, and by the next as well: at a rate of two hundred ticks a second, of
        # a game that is frozen, it makes up for three seconds with six hundred loops, and whose lag comes to a minute its watchdog kills.
        time.sleep(0.7)
    packs.off(p, "wrong")
    return out


def record(p) -> dict:
    out = {}
    for part, plays in {"pack_recipes_shown": shown, "pack_recipes_made": made, "pack_recipes_reload": reload, "pack_recipes_wrong": wrong}.items():
        if p.only and part not in p.only:
            continue
        for c in (p.a, p.b):
            p.console(f"gamemode creative {c.name}")
        out[part] = plays(p)
    return out
