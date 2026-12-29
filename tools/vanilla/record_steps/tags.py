# SPDX-License-Identifier: GPL-3.0-or-later
"""The tags of data packs (docs/conventions/data-packs.md, "Tags"): what a pack's files say of them together, as a client is told it and as a line
knows it (`tags_names`), what the game asks of them as it runs, of a block, a mob, a hit, a stack (`tags_asked`), and what is drawn by those of loot tables and
all they are made of (`tags_loot`) - before a /reload, after another, and with the pack off.

The packs are written as packs.py writes them, one for each part: a pack that a part has switched off is off for the next one too."""
import json
import shutil
import time

import mcproto as mc

from . import packs

PARTS = {"tags_names", "tags_asked", "tags_loot"}


def write(name: str, tags: dict, files: dict | None = None, filtered: list | None = None) -> None:
    """The pack is these tags - "x:block/mine" -> what it names, or the whole file - and `files`, and nothing else."""
    shutil.rmtree(packs.packs_folder() / name, ignore_errors=True)
    meta = {"pack": {"description": f"pack {name}", **packs.META}} | ({"filter": {"block": [{"path": path} for path in filtered]}} if filtered else {})
    packs.write(name, {f"data/{of.split(':')[0]}/tags/{of.split(':')[1]}.json": what if isinstance(what, (dict, str)) else {"values": what}
                       for of, what in tags.items()} | (files or {}), meta)


def anew(p, *names: str) -> None:
    """The packs are read, and what they hold is taken, those among them; and who is here has been told."""
    mark = len(p.a.chat)
    packs.anew(p)
    assert not [m for m in p.a.said(mark) if "commands.reload.failure" in json.dumps(m)], "the pack was not taken"
    on = json.dumps(packs.told(p, "datapack list enabled"))
    for name in names:
        assert f"file/{name}" in on, f"{name} is not on"
    for _ in range(4):      # (here a client is told a loop or two later)
        p.sync()


def names(p) -> list:
    out = p.steps("tags_names")
    own = p.a.tags

    def told() -> dict:
        """What a client was told that is another than what it had from the start: by registry and name; None: it is gone."""
        now = p.a.tags
        return {r: {t: now.get(r, {}).get(t) for t in sorted(now.get(r, {}).keys() | own.get(r, {}).keys()) if now.get(r, {}).get(t) != own.get(r, {}).get(t)}
                for r in sorted(now.keys() | own.keys())}

    def known(what: str) -> None:
        lines = ("execute if block ~ ~-1 ~ #x:mine", "clear @s #x:mine 0", "clear @s #x:nothing 0", "clear @s #x:bad 0", "clear @s #x:broken 0", "clear @s #minecraft:boats 0",
                 "execute if entity @e[type=#x:mine]", "execute if biome ~ ~ ~ #x:mine", "locate structure #x:mine", "locate biome #x:none",
                 "execute if items entity @s container.* #x:mine", "execute if items entity @s container.* #x:none")
        out.append((f"lines, {what}", {line: packs.told(p, line) for line in lines}))
        out.append((f"suggested, {what}", {line: packs.suggested(p, line) for line in ("/locate structure #x", "/locate biome #x", "/locate poi #x")}))
        out.append((f"what a client was told, {what}", told()))

    known("without a pack")
    write("names", {
        "x:block/mine": ["stone", "#minecraft:logs", "grass_block", "stone"], "x:item/mine": ["stick", {"id": "x:none", "required": False}, {"id": "minecraft:stone"}],
        "x:item/nothing": [], "x:item/empty": "", "x:item/bad": ["stick", "x:none"], "x:item/broken": "{", "x:item/number": [1], "x:item/no_values": {},
        "x:item/needs_bad": ["#x:bad"], "x:item/may_need_bad": ["stone", {"id": "#x:bad", "required": False}], "x:item/deep/er": ["#x:mine", "dirt"],
        "x:item/round_a": ["stone", {"id": "#x:round_b", "required": False}], "x:item/round_b": ["dirt", "#x:round_a"], "x:entity_type/mine": ["pig", "player"],
        "x:worldgen/biome/mine": ["plains", "#is_ocean"], "x:worldgen/structure/mine": ["village_plains"], "x:fluid/mine": ["water"], "x:game_event/mine": ["step"],
        "x:point_of_interest_type/mine": ["home"], "x:enchantment/mine": ["sharpness"], "x:damage_type/mine": ["fall"], "x:instrument/mine": ["ponder_goat_horn"],
        "x:banner_pattern/mine": ["creeper"], "x:potion/mine": ["swiftness"], "x:mob_effect/mine": ["speed"], "x:sound_event/mine": ["entity.pig.ambient"],
        "x:blocks/old": ["stone"], "minecraft:item/planks": ["bedrock", "oak_planks"], "minecraft:item/boats": {"values": ["stick"], "replace": True},
        "minecraft:block/climbable": [{"id": "minecraft:iron_chain", "required": False}], "minecraft:enchantment/curse": ["mending"]})
    # (What the filter takes no recipe and no table names, but other tags do: else the whole reload fails.)
    write("over", {"x:item/mine": ["dirt"], "x:block/mine": {"values": ["clay"], "replace": True}, "minecraft:item/planks": {"values": 5}},
          filtered=["^tags/item/(fishes|parrot_food)\\.json$", "^tags/fluid/water"])
    packs.told(p, "give @s stick 3")
    anew(p, "names", "over")
    known("with two packs")
    write("over", {})
    anew(p, "names", "over")
    known("with one")
    # A registry that is left without any tag keeps what it had.
    write("over", {}, filtered=["^tags/(fluid|game_event)/"])
    anew(p, "names", "over")
    out.append(("what a client was told, a filter over all of a registry's", told()))
    packs.off(p, "names", "over")
    for _ in range(4):
        p.sync()
    known("with both off")
    packs.told(p, "clear @s")
    return out


# What the pack of `tags_asked` says: each of these is asked below in one way at least.
ASKED = {
    "block/snow": ["stone"], "block/supports_crops": ["stone"], "block/supports_nether_wart": ["stone"], "block/supports_sugar_cane": ["stone"],
    "block/supports_cactus": ["stone"], "block/supports_vegetation": ["stone"], "block/supports_bamboo": ["stone"], "block/walls": ["oak_fence"],
    "block/fences": {"values": ["nether_brick_fence"], "replace": True}, "block/shulker_boxes": ["stone"], "block/nether_portal_frame": ["stone"],
    "block/copper": ["stone"], "block/beacon_base_blocks": ["stone"], "block/anvil": ["stone"],
    "block/rails": {"values": ["powered_rail"], "replace": True},
    "block/causes_suffocation": {"values": ["dirt"], "replace": True}, "item/cow_food": {"values": ["stick"], "replace": True},
    "item/enchantable/sharp_weapon": {"values": ["stick"], "replace": True}, "enchantment/curse": ["sharpness"],
    "enchantment/exclusive_set/damage": {"values": ["unbreaking"], "replace": True}, "entity_type/inverted_healing_and_harm": ["pig"],
    "entity_type/undead": ["cow"], "damage_type/bypasses_invulnerability": ["generic"]}


def asked(p) -> list:
    out = p.steps("tags_asked")
    a, b = p.a, p.b

    def holds(line: str) -> bool:
        return packs.told(p, f"execute if {line}")[0].get("translate") == "commands.execute.conditional.pass"

    def set_up(*blocks: tuple) -> None:
        for (x, y, z), block in blocks:
            p.console(f"setblock {p.w(x, y, z)} {block}")

    def blocks() -> dict:
        """Each on a stone of its own, and then the block beside it changes: what cannot stay goes."""
        p.console(f"fill {p.w(0, 0, 4)} {p.w(24, 9, 12)} air")
        p.run(2)
        found = {}
        # (...on what always holds it for a moment: it is the stone that is to be asked.)
        for n, (plant, ground) in enumerate({"wheat": "farmland", "nether_wart": "soul_sand", "sugar_cane": "dirt", "cactus": "sand", "dandelion": "dirt",
                                             "bamboo": "dirt"}.items()):
            x = 3 * n
            set_up(((x, 0, 5), ground), ((x, 0, 6), "water" if plant == "sugar_cane" else "stone"), ((x, 1, 5), plant), ((x, 1, 6), "glass" if plant != "cactus" else "air"),
                   ((x, 2, 5), "air"), ((x + 1, 0, 5), "stone"))
            p.console(f"setblock {p.w(x, 0, 5)} stone")
            p.run(3)
            found[plant] = holds(f"block {p.w(x, 1, 5)} {plant}")
        set_up(((0, 0, 9), "grass_block"), ((0, 1, 9), "stone"))
        found["snowy"] = holds(f"block {p.w(0, 0, 9)} grass_block[snowy=true]")
        set_up(((2, 0, 9), "iron_bars"), ((3, 0, 9), "oak_fence"))
        found["bars reach for a fence"] = holds(f"block {p.w(2, 0, 9)} iron_bars[east=true]")
        set_up(((5, 0, 9), "oak_fence"), ((6, 0, 9), "oak_fence"))
        found["a fence for a fence"] = holds(f"block {p.w(5, 0, 9)} oak_fence[east=true]")
        set_up(((8, 0, 9), "iron_bars"), ((9, 0, 9), "stone"))
        found["bars for a stone"] = holds(f"block {p.w(8, 0, 9)} iron_bars[east=true]")
        p.console(f"fill {p.w(11, 0, 9)} {p.w(14, 4, 9)} stone")
        p.console(f"fill {p.w(12, 1, 9)} {p.w(13, 3, 9)} air")
        p.console(f"setblock {p.w(12, 1, 9)} fire")
        found["a portal in stone"] = holds(f"block {p.w(13, 3, 9)} nether_portal")
        p.console(f"fill {p.w(16, 0, 8)} {p.w(18, 0, 10)} stone")
        p.console(f"setblock {p.w(17, 1, 9)} beacon")
        p.run(82)
        found["a beacon on stone"] = p.said(a, f"data get block {p.w(17, 1, 9)} Levels")
        set_up(((21, 0, 9), "stone"), ((21, 1, 9), "carved_pumpkin"))
        p.run(1)
        found["a golem on stone"] = (holds("entity @e[type=copper_golem]"), holds(f"block {p.w(21, 0, 9)} copper_chest"))
        p.console("kill @e[type=copper_golem]")
        set_up(((3, 0, 11), "stone"), ((4, 0, 11), "stone"), ((3, 1, 11), "rail"), ((4, 1, 11), "rail"))
        found["a rail joins a rail"] = holds(f"block {p.w(4, 1, 11)} rail[shape=east_west]")
        # What falls hurts by itself if it is an anvil.
        p.console(f"summon falling_block {p.w(22, 5, 5)} {{BlockState:{{id:stone}},NoGravity:1b,Time:1}}")
        found["a stone that falls"] = p.said(a, "data get entity @e[type=falling_block,limit=1] HurtEntities")
        p.console("kill @e[type=falling_block]")
        p.console(f"fill {p.w(0, 0, 4)} {p.w(24, 9, 12)} air")
        p.run(2)
        return found

    def mobs() -> dict:
        still = "Silent:1b,PersistenceRequired:1b,attributes:[{id:movement_speed,base:0}]"
        p.console("kill @e[type=!player]")
        p.run(25)
        found = {}
        # In a block: it chokes there or does not.
        for block in ("stone", "dirt"):
            p.console("kill @e[type=pig]")
            p.run(25)
            p.console(f"summon chicken {p.w(6, 0, 6)} {{{still},Tags:[in]}}")
            p.run(2)
            p.console(f"fill {p.w(5, 0, 5)} {p.w(7, 1, 7)} {block}")
            p.run(11)
            found[f"in {block}"] = p.said(a, "data get entity @e[tag=in,limit=1] Health")
            p.console(f"fill {p.w(5, 0, 5)} {p.w(7, 1, 7)} air")
            p.console("kill @e[type=chicken]")
        # In a fluid: how fast something sinks there, that has no mind of its own (what is water and what is lava to a body is a tag's to say, what
        # burns and what puts out is not).
        for fluid, x in (("water", 18), ("lava", 22)):
            p.console(f"fill {p.w(x - 1, 0, 5)} {p.w(x + 1, 3, 7)} glass")
            p.console(f"fill {p.w(x, 0, 6)} {p.w(x, 3, 6)} {fluid}")
            p.console(f"summon armor_stand {p.w(x, 3, 6)} {{Invulnerable:1b,Tags:[sinks]}}")
            p.run(6)
            found[f"how deep in {fluid}"] = p.said(a, "data get entity @e[tag=sinks,limit=1] Pos[1]")
            found[f"how fast in {fluid}"] = p.said(a, "data get entity @e[tag=sinks,limit=1] Motion[1]")
            found[f"burning in {fluid}"] = p.said(a, "data get entity @e[tag=sinks,limit=1] Fire")
            p.console("kill @e[tag=sinks]")
            p.console(f"fill {p.w(x - 1, 0, 5)} {p.w(x + 1, 3, 7)} air")
        p.console(f"summon pig {p.w(9, 0, 6)} {{{still},Tags:[ill],Health:8f}}")
        p.console(f"summon cow {p.w(12, 0, 6)} {{{still},Tags:[cow]}}")
        p.console(f"summon pig {p.w(15, 0, 6)} {{{still},Tags:[safe],Invulnerable:1b}}")
        p.run(2)
        p.console("effect give @e[tag=ill] instant_health 1 0")
        p.run(1)
        found["a pig that is healed"] = p.said(a, "data get entity @e[tag=ill,limit=1] Health")
        found["one that nothing hurts"] = (packs.told(p, "damage @e[tag=safe,limit=1] 3 generic"), p.said(a, "data get entity @e[tag=safe,limit=1] Health"))
        p.console(f"tp {b.name} {p.w(12, 0, 7)}")
        p.run(1)
        cow = next(e for e in b.entities if b.entities[e].type == mc.ENTITY_TYPE["kCow"])
        for item in ("wheat", "stick"):
            p.console("data merge entity @e[tag=cow,limit=1] {InLove:0}")
            p.console(f"item replace entity {b.name} weapon.mainhand with {item} 2")
            b.send("interact", mc.interact(cow))
            for _ in range(3):
                p.sync()
            found[f"a cow and a {item}"] = p.said(a, "data get entity @e[tag=cow,limit=1] InLove")
        # Smite is for #undead: of a sword that has it, on a cow.
        p.console(f"item replace entity {b.name} weapon.mainhand with diamond_sword[enchantments={{smite:5}}]")
        p.console("data merge entity @e[tag=cow,limit=1] {Health:10f}")
        p.console("attribute @e[tag=cow,limit=1] max_health base set 200")
        p.console("data merge entity @e[tag=cow,limit=1] {Health:200f}")
        p.run(20)
        b.send("attack", mc.varint(cow))
        for _ in range(3):
            p.sync()
        p.run(1)
        found["smite on a cow"] = p.said(a, "data get entity @e[tag=cow,limit=1] Health")
        p.console("kill @e[type=!player]")
        p.run(25)
        return found

    def stacks() -> dict:
        found = {}
        # (What goes with what is asked of a stick as well: with the pack it is what takes them, and a sword is not.)
        for item, enchantment in (("stick", "sharpness"), ("diamond_sword", "sharpness"), ("stick[enchantments={smite:1}]", "sharpness"),
                                  ("stick[enchantments={unbreaking:1}]", "sharpness"), ("diamond_sword[enchantments={smite:1}]", "sharpness"),
                                  ("diamond_sword[enchantments={sharpness:1}]", "unbreaking")):
            p.console(f"item replace entity {a.name} weapon.mainhand with {item}")
            found[f"{enchantment} on {item}"] = packs.told(p, f"enchant @s {enchantment}")
        p.console(f"clear {a.name}")
        return found

    def all_of(what: str) -> None:
        for name, ask in (("blocks", blocks), ("mobs", mobs), ("stacks", stacks)):
            for asked_of, answer in ask().items():
                out.append((f"{what}, {name}: {asked_of}", {"is": answer}))

    all_of("without a pack")
    write("asked", {f"minecraft:{of}": what for of, what in ASKED.items()})
    anew(p, "asked")
    all_of("with it")
    # One that an item is made with - a pickaxe's blocks, and with them the rails - cannot be none (since 26.4: ReloadableServerResources.loadResources
    # makes the items' components of the tags that it has read): nothing is taken of that reload.
    write("asked", {"minecraft:block/rails": ["x:none"]})
    out.append(("with a tag gone that an item needs", {"said": packs.told(p, "reload", 2)}))
    # A tag that is none any more, for it names what is not there.
    write("asked", {"minecraft:block/mineable/pickaxe": {"values": ["stone"], "replace": True}, "minecraft:item/cow_food": ["x:none"], "minecraft:block/fences": ["x:none"], "minecraft:entity_type/undead": ["x:none"],
                    "minecraft:item/enchantable/sharp_weapon": ["x:none"], "minecraft:enchantment/exclusive_set/damage": ["x:none"], "minecraft:block/snow": ["x:none"],
                    "minecraft:block/anvil": ["x:none"], "minecraft:block/rails": ["x:none"],
                    "minecraft:fluid/water": ["x:none"], "minecraft:fluid/lava": {"values": ["water"], "replace": True}})
    anew(p, "asked")
    all_of("with tags that are gone")
    packs.off(p, "asked")
    for _ in range(4):
        p.sync()
    all_of("with it off")
    return out


def drawn(p) -> list:
    """Tags of what a reload reads anew: whoever takes a set of tables, conditions, modifiers, slot sources or numbers takes the name of one."""
    out = p.steps("tags_loot")
    a = p.a

    def table(*entries: dict, rolls: int = 1, **more) -> dict:
        return {"pools": [{"rolls": rolls, "entries": list(entries)}], **more}

    def item(name: str, **more) -> dict:
        return {"type": "item", "name": name, **more}

    def of(tag: str, **more) -> dict:
        return {"type": "loot_table", "value": tag, **more}

    def count(n) -> dict:
        return {"type": "set_count", "count": n}

    files = {
        "loot_table/a": table(item("stone")), "loot_table/b": table(item("dirt")), "loot_table/c": table(item("sand")),
        # (Sixty rolls: whichever of three comes with a like chance has come by then.)
        "loot_table/one": table(of("#x:some", expand=True), rolls=60), "loot_table/all": table(of("#x:some")), "loot_table/weighed": table(of("#x:some", expand=True, weight=5), rolls=60),
        "loot_table/empty": table(of("#x:nobody", expand=True), of("#x:nobody")), "loot_table/nested": table(of("#x:deep")),
        "loot_table/shaped": table(item("apple"), modifier="#x:mods"), "loot_table/sequence": table(item("apple"), modifier={"type": "sequence", "functions": "#x:mods"}),
        "loot_table/when": table(item("bone", condition={"type": "all_of", "terms": "#x:conds"}), item("stick", condition={"type": "inverted", "term": {"type": "any_of", "terms": "#x:conds"}})),
        "loot_table/slots": table({"type": "slots", "slot_source": "#x:slots"}),
        "loot_table/numbers": table(item("clay_ball", modifier=count({"type": "add", "inputs": "#x:ints"}))),
        "item_modifier/two": count(2), "item_modifier/more": {"type": "set_count", "count": 3, "add": True},
        "predicate/yes": {"type": "random_chance", "chance": 1}, "predicate/no": {"type": "random_chance", "chance": 0},
        "slot_source/first": {"type": "slot_range", "source": "this", "slots": "hotbar.0"}, "slot_source/second": {"type": "slot_range", "source": "this", "slots": "hotbar.1"},
        "context_int_provider/four": 4, "context_int_provider/seven": 7,
    }
    tags = {"x:loot_table/some": ["x:a", "x:b", {"id": "x:gone", "required": False}, "x:c", "x:a"], "x:loot_table/nobody": [{"id": "x:gone", "required": False}],
            "x:loot_table/deep": ["#x:some", "blocks/diamond_block", {"id": "#x:lost", "required": False}], "x:loot_table/misses": ["x:a", "#x:lost"],
            "x:item_modifier/mods": ["x:two", "x:more"], "x:predicate/conds": ["x:yes"], "x:slot_source/slots": ["x:first", "x:second"], "x:context_int_provider/ints": ["x:four", "x:seven"]}
    # What a line writes out, by the tags that are in force.
    inline = ("loot give @s loot {pools:[{rolls:1,entries:[{type:loot_table,value:'#x:some'}]}]}", "loot give @s loot {pools:[{rolls:1,entries:[{type:loot_table,value:'#x:misses'}]}]}",
              "loot give @s loot {pools:[{rolls:1,entries:[{type:loot_table,value:['#x:some']}]}]}", "item modify entity @s hotbar.0 '#x:mods'", "item modify entity @s hotbar.0 ['#x:mods']",
              "execute if predicate {type:any_of,terms:'#x:conds'}", "execute if predicate {type:any_of,terms:'#x:none'}")

    def all_of(what: str) -> None:
        for name in sorted(f[11:] for f in files if f.startswith("loot_table/")):
            p.console(f"clear {a.name}")
            p.console(f"item replace entity {a.name} hotbar.0 with diamond 2")
            p.console(f"item replace entity {a.name} hotbar.1 with emerald 3")
            p.console(f"setblock {p.w(3, 0, 3)} chest")
            p.console(f"execute as {a.name} at @s run loot insert {p.w(3, 0, 3)} loot x:{name}")
            p.run(1)
            there = [i for i in ("stone", "dirt", "sand", "diamond_block", "apple", "bone", "stick", "diamond", "emerald", "clay_ball")
                     if "conditional.pass" in json.dumps(p.said(a, f"execute if items block {p.w(3, 0, 3)} container.* {i}"))]
            out.append((f"{what}: x:{name}", {"there": there, "how many": p.said(a, f"execute if items block {p.w(3, 0, 3)} container.* *") if name not in ("one", "weighed") else None}))
            p.console(f"setblock {p.w(3, 0, 3)} air")
        p.console(f"item replace entity {a.name} hotbar.0 with diamond 2")
        for line in inline:
            words = json.dumps(packs.told(p, line))
            out.append((f"{what}, {line}", {"taken": "success" in words or "conditional.pass" in words}))
        # A chest that somebody opens, in a world that has it already.
        p.console(f"setblock {p.w(5, 0, 3)} chest{{LootTable:\"x:all\"}}")
        out.append((f"{what}: a chest", {"is": p.said(a, f"execute if items block {p.w(5, 0, 3)} container.* *")}))

    def refused(what: str, tags_: dict, files_: dict) -> None:
        """Whether a reload fails of that: then all is as it was."""
        write("drawn", tags_, {f"data/x/{path}.json": json.dumps(said) for path, said in files_.items()})
        mark = len(a.chat)
        packs.anew(p)
        out.append((what, {"refused": "commands.reload.failure" in json.dumps(a.said(mark))}))
        out.append((f"{what}, and then", {"is": p.said(a, "loot give @s loot x:all")}))

    def take(tags_: dict) -> None:
        write("drawn", tags_, {f"data/x/{path}.json": json.dumps(said) for path, said in files.items()})
        anew(p, "drawn")

    take(tags)
    all_of("with them")
    take({**tags, "x:loot_table/some": ["x:c"], "x:item_modifier/mods": ["x:more"], "x:predicate/conds": ["x:yes", "x:no"], "x:slot_source/slots": [], "x:context_int_provider/ints": []})
    all_of("with others")
    refused("a table names a tag that nobody has", {k: v for k, v in tags.items() if k != "x:loot_table/some"}, files)
    refused("a tag has to have a table that nobody has", {**tags, "x:loot_table/lonely": ["x:gone"]}, files)
    refused("a tag has to have a predicate that nobody has", {**tags, "x:predicate/lonely": ["x:gone"]}, files)
    refused("a tag of recipes has to have one that nobody has", {**tags, "x:recipe/lonely": ["x:gone"]}, files)
    refused("a tag of advancements has to have one that nobody has", {**tags, "x:advancement/lonely": ["x:gone"]}, files)
    refused("a table comes back to itself by a tag", {**tags, "x:loot_table/some": ["x:a", "x:all"]}, files)
    refused("a tag names a tag that nobody has", {**tags, "x:loot_table/lonely": ["#x:gone"]}, files)
    packs.off(p, "drawn")
    for _ in range(4):
        p.sync()
    return out


def record(p) -> dict:
    parts = {"tags_names": names, "tags_asked": asked, "tags_loot": drawn}
    began = time.time()
    found = {}
    for name, play in parts.items():
        if not p.only or name in p.only:
            found[name] = play(p)
            print(f"{name}: {time.time() - began:.1f} s so far", flush=True)
    return found
