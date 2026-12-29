#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A world of an older version for the tests of this one (scenarios/worlds264.py): made by that version's own server, on the tests of its
own checkout, while there is one - before a move to the next version of the game is begun.

    python3 tests/integration/kept_world.py <that checkout>/tests/integration <its server> tests/integration/data/world_<version> [packs]

writes <...>.zip, the world - a few chunks of a flat one, with something of everything that has a number in a file -, and <...>.json:
what its server answered of it, a question and its answer each, which is what the next one has to say of the same files. With `packs` it is another world, with
a data pack in it (PACK): what that brought stands in the files by numbers behind the jar's, of which the next version has more.
"""
import json
import os
import re
import struct
import sys
import tempfile
import zipfile

# The biome of the blocks about the edge between two chunks (x = 15 | 16), up to which another one was filled in.
EDGE = [(x, -60, z) for x in range(12, 20) for z in range(2, 14, 2)]

DRINK = '{id:"minecraft:apple",count:3,components:{"minecraft:consumable":{%s}}}'
WORN = '{id:"minecraft:stone",count:1,components:{"minecraft:equippable":{slot:"head"%s}}}'
STACKS = [
    DRINK % "", DRINK % 'sound:"minecraft:block.anvil.land",consume_seconds:2f,on_consume_effects:[{type:"minecraft:apply_effects",effects:[{id:"minecraft:infested",duration:100}],probability:0.5f}]',
    DRINK % 'sound:"minecraft:intentionally_empty"', WORN % "", WORN % ',equip_sound:"minecraft:block.anvil.land",allowed_entities:["minecraft:zombie","minecraft:pig"]',
    '{id:"minecraft:diamond_sword",count:1,components:{"minecraft:enchantments":{"minecraft:sharpness":3,"minecraft:looting":2},"minecraft:tooltip_display":{hidden_components:["minecraft:enchantments","minecraft:damage"]},"minecraft:damage":7,"minecraft:custom_name":{text:"Bite",color:"red"}}}',
    '{id:"minecraft:bundle",count:1,components:{"minecraft:bundle_contents":[{id:"minecraft:potion",count:1,components:{"minecraft:potion_contents":{potion:"minecraft:strong_healing",custom_effects:[{id:"minecraft:weaving",duration:20}]}}},{id:"minecraft:music_disc_cat",count:1,components:{"minecraft:tooltip_display":{hide_tooltip:1b}}}]}}',
    '{id:"minecraft:shulker_box",count:1,components:{"minecraft:container":[{slot:3,item:{id:"minecraft:zombie_spawn_egg",count:2,components:{"minecraft:entity_data":{id:"minecraft:zombie",equipment:{head:%s}}}}}]}}' % (WORN % ""),
    '{id:"minecraft:stick",count:1,components:{"minecraft:tool":{rules:[{blocks:["minecraft:calcite","minecraft:jukebox"],speed:3f}]},"minecraft:break_sound":"minecraft:item.shield.break"}}',
    '{id:"minecraft:firework_rocket",count:3,components:{"minecraft:fireworks":{flight_duration:2b,explosions:[{shape:"star",colors:[I;255]}]}}}',
    '{id:"minecraft:white_banner",count:1,components:{"minecraft:banner_patterns":[{pattern:"minecraft:creeper",color:"red"},{pattern:"minecraft:globe",color:"blue"}]}}',
    '{id:"minecraft:music_disc_mall",count:1,components:{"minecraft:jukebox_playable":"minecraft:mellohi"}}', '{id:"minecraft:suspicious_stew",count:1,components:{"minecraft:suspicious_stew_effects":[{id:"minecraft:blindness",duration:160}]}}',
    '{id:"minecraft:iron_chestplate",count:1,components:{"minecraft:trim":{material:"minecraft:gold",pattern:"minecraft:silence"},"minecraft:attribute_modifiers":[{type:"minecraft:max_health",id:"a:b",amount:2d,operation:"add_value",slot:"chest"}]}}',
    '{id:"minecraft:written_book",count:1,components:{"minecraft:written_book_content":{title:"T",author:"A",pages:["one",{text:"two"}]}}}',
    '{id:"minecraft:poisonous_potato",count:64}', '{id:"minecraft:trident",count:1}', '{id:"minecraft:wind_charge",count:5}',
]
ITEMS = "Items:[%s]" % ",".join(f"{{Slot:{i}b,{stack[1:]}" for i, stack in enumerate(STACKS))
EACH = [f"Items[{i}]" for i in range(len(STACKS))]     # (one by one: a line of the log has an end)
HOVER = '{text:"look",hover_event:{action:"show_item",id:"minecraft:apple",count:1,components:{"minecraft:consumable":{}}}}'
# What stands where, and what is asked of it: all of its tag, or a path into it - what time does not change of it.
BLOCKS = {
    (1, -59, 1): ("barrel{%s}" % ITEMS, EACH),
    (3, -59, 1): ('jukebox[has_record=true]{RecordItem:{id:"minecraft:music_disc_far",count:1}}', ["RecordItem"]),
    (5, -59, 1): ("jukebox[has_record=false]", None),
    (7, -59, 1): ('brewing_stand{Fuel:20b,Items:[{Slot:0b,id:"minecraft:potion",count:1,components:{"minecraft:potion_contents":{potion:"minecraft:long_swiftness"}}},{Slot:4b,id:"minecraft:blaze_powder",count:2}]}', ["Items"]),
    (9, -59, 1): ('beehive{bees:[{entity_data:{id:"minecraft:bee",CustomName:"Maja"},ticks_in_hive:7,min_ticks_in_hive:900000}]}', ["bees[0].entity_data"]),
    (11, -59, 1): ("oak_sign[rotation=4]{front_text:{messages:[%s,\"\",\"\",\"\"]},is_waxed:1b}" % HOVER, [""]),
    (13, -59, 1): ('spawner{SpawnData:{entity:{id:"minecraft:zombie",equipment:{head:%s}}}}' % (WORN % ""), ["SpawnData"]),
    (17, -59, 1): ('chain_command_block{Command:"say x",CustomName:"Cb",SuccessCount:1}', ["Command", "CustomName", "SuccessCount"]),
    (19, -59, 1): ('decorated_pot{sherds:{front:{id:"minecraft:angler_pottery_sherd"},back:{id:"minecraft:brick"}},item:{id:"minecraft:diamond",count:3}}', ["sherds", "item"]),
    (21, -59, 1): ('chest[facing=east]{LootTable:"minecraft:chests/igloo_chest",LootTableSeed:5L}', ["LootTable"]),
    (23, -59, 1): ('lectern[has_book=true]{Book:%s}' % STACKS[14], ["Book"]),
    (25, -59, 1): ("red_bed[part=foot,facing=east]", None), (26, -59, 1): ("red_bed[part=head,facing=east]", None),
    (1, -59, 14): ("lightning_rod[facing=up]", None), (3, -59, 14): ("lodestone", None), (5, -59, 14): ("composter[level=3]", None), (7, -59, 14): ("bell[attachment=floor]", None),
    (9, -59, 14): ("poplar_log[axis=x]", None), (11, -59, 14): ("waxed_oxidized_copper_bulb[lit=true]", None), (13, -59, 14): ("sulfur", None), (17, -59, 14): ("creaking_heart[natural=true]", None),
    (19, -59, 14): ("test_block[mode=fail]", None), (21, -59, 14): ("zombie_head[rotation=9]", None), (23, -59, 14): ("stonecutter[facing=west]", None), (25, -59, 14): ("mossy_stone_brick_wall[up=true,north=tall]", None),
}
STILL = 'NoAI:1b,PersistenceRequired:1b,NoGravity:1b,Invulnerable:1b,Tags:["kept"]'
# Who is there, and what is asked of it.
ENTITIES = {
    "zombie": ('equipment:{head:%s,mainhand:{id:"minecraft:trident",count:1}},active_effects:[{id:"minecraft:infested",duration:-1}],attributes:[{id:"minecraft:max_health",base:33d}]' % (WORN % ""),
               ["equipment", "active_effects"]),
    "pig": ("variant:\"minecraft:cold\"", ["variant"]), "villager": ('VillagerData:{type:"minecraft:jungle",profession:"minecraft:fletcher",level:3},Offers:{Recipes:[{buy:{id:"minecraft:stick",count:32},sell:%s,maxUses:9}]}' % (DRINK % ""), ["VillagerData", "Offers"]),
    "armor_stand": ("equipment:{head:%s}" % (WORN % ""), ["equipment"]), "item": ("Item:%s,Age:-32768s,PickupDelay:32767s" % (DRINK % ""), ["Item"]),
    "arrow": ('item:{id:"minecraft:tipped_arrow",count:1,components:{"minecraft:potion_contents":{potion:"minecraft:long_swiftness"}}},pickup:1b', ["item"]),
    "falling_block": ('BlockState:{id:"minecraft:jukebox",properties:{has_record:"true"}},Time:-100000', ["BlockState"]), "item_frame": ("Facing:1b,Fixed:1b,Item:%s" % (DRINK % ""), ["Item"]),
    "chest_minecart": ('Items:[{Slot:4b,id:"minecraft:warped_stem",count:7}]', ["Items"]), "snowball": ('Item:{id:"minecraft:snowball",count:1}', ["Item"]),
    "area_effect_cloud": ('Duration:-1,Radius:1f,potion_contents:{potion:"minecraft:poison"}', ["potion_contents"]), "text_display": ("text:%s" % HOVER, []),
    "block_display": ('block_state:{id:"minecraft:poplar_stairs",properties:{half:"top"}}', []), "item_display": ("item:%s" % (DRINK % ""), []),
}
EFFECTS = ["speed", "resistance", "oozing", "breath_of_the_nautilus"]
OF_BOB = [*(each.replace("Items", "Inventory") for each in EACH), "equipment", "active_effects", "XpLevel", "Tags", "respawn", "RootVehicle"]


def make(srv, join) -> tuple:
    say = srv.console
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    b = srv.client()
    join(b, "Bob", view=2)
    b.send("player_loaded")
    say("gamerule spawn_mobs false"), say("gamerule keep_inventory true"), say("tick freeze"), say("difficulty easy")
    say("fillbiome 4 -64 0 15 -40 15 minecraft:pale_garden")
    for (x, y, z), (what, _) in BLOCKS.items():
        say(f"setblock {x} {y} {z} {what} strict")
    for i, (name, (more, _)) in enumerate(ENTITIES.items()):
        say(f"summon {name} {2 * i + 1}.5 -58 8.5 {{{STILL},{more}}}")
    # What it is in the middle of as it stops: water and lava that are to flow, a repeater that is to be on.
    say("setblock 3 -52 4 water"), say("setblock 9 -52 4 lava")
    say("setblock 20 -60 4 repeater[facing=west,delay=4]"), say("setblock 19 -60 4 redstone_block")
    for i, stack in enumerate(STACKS):
        of = re.fullmatch(r'\{id:"([^"]+)",count:(\d+)(?:,components:\{(.*)\})?\}', stack)
        parts = split(of[3] or "")
        item = f"{of[1]}[{','.join(p.replace(':', '=', 2).replace('=', ':', 1) if p[0] != chr(34) else p[1:].replace(chr(34) + ':', '=', 1) for p in parts)}] {of[2]}"
        say(f"item replace entity Bob container.{i} with {item}"), say(f"item replace entity Bob enderchest.{i} with {item}")
    say("item replace entity Bob armor.chest with elytra"), say("item replace entity Bob weapon.offhand with shield")
    for effect in EFFECTS:
        say(f"effect give Bob {effect} infinite 1")
    say("experience add Bob 30 levels"), say("spawnpoint Bob 10 -59 10"), say("advancement grant Bob only story/root"), say("tag Bob add kept"), say("attribute Bob luck base set 3")
    say("scoreboard objectives add o dummy"), say("scoreboard players set Bob o 5"), say("data merge storage k:v {a:[1b,2b]}")
    say('summon oak_chest_boat 12.5 -59 10.5 {NoGravity:1b,Items:[{Slot:2b,%s]}' % (DRINK % "")[1:]), say("ride Bob mount @e[type=oak_chest_boat,limit=1]")
    srv.typed()
    for c in (a, b):        # (what they were sent is nobody's: they take it, and a tick goes by)
        for n in range(3):
            c.send("ping_request", struct.pack(">q", n))
            while c.recv()[0] != "pong_response":
                pass
    return a, b


# A pack that adds to four registries: to two that 26.4 added to as well - songs, biomes -, and to two that are as they were.
_BIOME = {"has_precipitation": False, "temperature": 0.5, "downfall": 0.5, "effects": {"water_color": 255}, "spawners": {}, "spawn_costs": {}, "carvers": [], "features": []}
_CHARM = {"description": "Charm", "supported_items": "minecraft:stick", "weight": 1, "max_level": 5, "min_cost": {"base": 1, "per_level_above_first": 1},
          "max_cost": {"base": 5, "per_level_above_first": 1}, "anvil_cost": 1, "slots": ["mainhand"]}
PACK = {f"{kind}/{name}": {**what} for kind, what in (
    ("jukebox_song", {"sound_event": "minecraft:block.anvil.land", "description": "Clang", "length_in_seconds": 3.0, "comparator_output": 7}), ("worldgen/biome", _BIOME),
    ("enchantment", _CHARM), ("painting_variant", {"asset_id": "minecraft:kebab", "width": 1, "height": 1})) for name in ("aaa", "mine", "zzz")}
OF_PACK = ['stick[jukebox_playable="t:mine"]', 'stick[jukebox_playable="t:zzz"]', 'stick[jukebox_playable="minecraft:relic"]', 'stick[jukebox_playable="minecraft:lava_chicken"]',
           'stick[enchantments={"t:aaa":2,"t:zzz":4,"minecraft:unbreaking":3}]', 'painting[painting/variant="t:mine"]', 'bundle[bundle_contents=[{id:"stick",count:1,components:{jukebox_playable:"t:aaa"}}]]']
FILLED = {(0, 0): "t:mine", (16, 0): "t:zzz", (0, 16): "minecraft:jungle", (16, 16): "minecraft:plains"}


def lay_pack(world: str) -> None:
    root = os.path.join(world, "datapacks", "t")
    files = {"pack.mcmeta": {"pack": {"description": "t", "min_format": 100, "max_format": 200}}, **{f"data/t/{name}.json": what for name, what in PACK.items()}}
    for name, what in files.items():
        os.makedirs(os.path.dirname(os.path.join(root, name)), exist_ok=True)
        with open(os.path.join(root, name), "w", encoding="utf-8") as f:
            json.dump(what, f)


def make_with_pack(srv, join) -> tuple:
    say = srv.console
    a = srv.client()
    join(a, "Alice", view=2)
    a.send("player_loaded")
    say("tick freeze"), say("gamerule spawn_mobs false"), say("setblock 4 -59 4 barrel strict")
    for (x, z), biome in FILLED.items():
        say(f"fillbiome {x} -64 {z} {x + 15} -40 {z + 15} {biome}")
    for i, item in enumerate(OF_PACK):
        say(f"item replace entity Alice container.{i} with {item}"), say(f"item replace block 4 -59 4 container.{i} with {item}")
    srv.typed()
    for n in range(3):
        a.send("ping_request", struct.pack(">q", n))
        while a.recv()[0] != "pong_response":
            pass
    return (a,)


def questions_of_pack() -> list:
    out = [f"data get block 4 -59 4 Items[{i}]" for i in range(len(OF_PACK))] + [f"data get entity Alice Inventory[{i}]" for i in range(len(OF_PACK))]
    # (About the place where the four meet, and in the middle of each.)
    for x, z in [(x, z) for x in range(13, 19) for z in (14, 15, 16, 17)] + [(5, 5), (25, 5), (5, 25), (25, 25)]:
        out += [f"execute if biome {x} -60 {z} {biome}" for biome in FILLED.values()]
    return out


def split(components: str) -> list:
    """The entries of a compound's text, as they stand between its commas."""
    out, depth, at, quoted = [], 0, 0, False
    for i, ch in enumerate(components):
        quoted ^= ch == '"'
        depth += 0 if quoted else (ch in "{[") - (ch in "}]")
        if ch == "," and depth == 0 and not quoted:
            out.append(components[at:i])
            at = i + 1
    return out + [components[at:]] if components else []


def questions() -> list:
    out = []
    for (x, y, z), (what, paths) in BLOCKS.items():
        out.append(f"execute if block {x} {y} {z} {what.split('{')[0]}")
        out += [f"data get block {x} {y} {z} {path}".rstrip() for path in paths or []]
    for name, (_, paths) in ENTITIES.items():
        out.append(f"execute if entity @e[type={name},tag=kept]")
        out += [f"data get entity @e[type={name},tag=kept,limit=1] {path}" for path in paths]
    out += [f"data get entity Bob {path}" for path in OF_BOB]
    out += [f"execute if items entity Bob enderchest.{i} {stack.split(chr(34))[1]}" for i, stack in enumerate(STACKS)]
    out += ["attribute @e[type=zombie,tag=kept,limit=1] max_health base get", "attribute Bob luck base get", "attribute Bob movement_speed modifier value get effect.speed"]
    out.append('execute if items entity Bob enderchest.11 *[jukebox_playable="minecraft:mellohi"]')
    out += ["execute if entity @a[name=Bob,advancements={story/root=true,story/mine_stone=false}]", "scoreboard players get Bob o", "data get storage k:v", "gamerule keep_inventory"]
    out += [f"execute positioned 8 -59 8 run locate poi {poi}" for poi in ("lightning_rod", "lodestone", "farmer", "meeting", "mason", "home")]
    out += [f"execute if biome {x} {y} {z} minecraft:pale_garden" for x, y, z in EDGE]
    return out


# What a log has besides: the answer to the question behind each (Server.typed), how long a tick takes.
NOISE = re.compile(r"The difficulty is|(tick|net|hub|work)\S*: |chunks: ")


def ask(srv, lines: list) -> list:
    """What the console is answered to each: a line of it, without the clock."""
    out = []
    for line in lines:
        since = len(srv.read_log())
        srv.console(line)
        srv.typed()
        said = [re.sub(r"^\[[^]]*\] ", "", s) for s in srv.read_log()[since:].splitlines()]
        out.append("\n".join(s for s in said if not NOISE.match(s)))
        assert len(out[-1]) < 1900, f"cut short, it may be: {line}"
    return out


if __name__ == "__main__":
    tests, exe, to = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), os.path.abspath(sys.argv[3])
    sys.path.insert(0, tests)
    os.chdir(tests)
    from run import Server, join  # noqa: E402 (of that checkout)
    with tempfile.TemporaryDirectory() as world:
        makes, asks = make, questions()
        if sys.argv[4:] == ["packs"]:
            lay_pack(world)
            makes, asks = make_with_pack, questions_of_pack()
        srv = Server(exe, world=world, generate_nether_and_end="false", view_distance=2, simulation_distance=2, level_seed="Glacier")
        try:
            there = makes(srv, join)    # (who is there stays until all is asked)
            said = ask(srv, asks)
        finally:
            code = srv.stop()
        assert code == 0 and there
        with zipfile.ZipFile(to + ".zip", "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
            for at, _, files in sorted(os.walk(world)):
                for name in sorted(files):
                    if name != "session.lock":
                        path = os.path.join(at, name)
                        z.writestr(zipfile.ZipInfo(os.path.relpath(path, world).replace(os.sep, "/"), (1980, 1, 1, 0, 0, 0)), open(path, "rb").read(), zipfile.ZIP_DEFLATED, 9)
    with open(to + ".json", "w", encoding="utf-8") as f:
        f.write("[\n" + ",\n".join(json.dumps(pair, ensure_ascii=False) for pair in zip(asks, said)) + "\n]\n")
    print(f"{to}.zip: {os.path.getsize(to + '.zip')} bytes, {len(said)} answers")
