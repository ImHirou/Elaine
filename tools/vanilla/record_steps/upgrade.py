# SPDX-License-Identifier: GPL-3.0-or-later
"""Structure templates that older versions of the game wrote (docs/conventions/old-versions.md): what becomes of each as it is placed.

A template of our own making, with the DataVersion of its day and its tags written as that version wrote them, is laid into the world's
`generated/upgrade/structure/`, placed by `/place template`, and what stands there is asked for: a block by the client that sees it, a
block entity and an entity by `/data get`. There is a case or more for every step of src/nbt/upgrade/steps.cpp.

Beside that, `upgrade_files` (left out unless UPGRADE_FILES names a directory): the same templates as our library brought them up,
<name>.nbt each, placed on vanilla after the old ones. What vanilla says of the two has to be the same, and only where it is not has the
recording an entry: so the port is held to vanilla without a server of ours that reads templates. `upgrade.py write <directory>` writes
the old ones for whoever makes those files."""
import gzip
import json
import os
import re
import struct
import sys
from pathlib import Path

if __name__ == "__main__":
    sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tests" / "integration"))
import mcproto as mc  # noqa: E402

PARTS = {"upgrade_blocks", "upgrade_block_entities", "upgrade_items", "upgrade_entities", "upgrade_files"}
VANILLA = Path(__file__).resolve().parents[3] / ".cache" / "vanilla-server"

# ---------------------------------------------------------------------------------------------- tags: a text -> the bytes of a file

TOKEN = re.compile(r'\s*(?:([{}\[\]:,;])|"((?:[^"\\]|\\.)*)"|\'((?:[^\'\\]|\\.)*)\'|([^\s{}\[\]:,;"\']+))')
SUFFIX = {"b": (1, ">b"), "s": (2, ">h"), "l": (4, ">q"), "f": (5, ">f"), "d": (6, ">d")}


def tag(text: str) -> tuple:
    """(type, payload) of a tag as text: `{a:1b,b:[I;1,2]}`. No more of the grammar than the cases below need."""
    at = 0

    def token():
        nonlocal at
        m = TOKEN.match(text, at)
        if not m:
            raise ValueError(f"no tag: {text[at:at + 40]}")
        at = m.end()
        if m[1]:
            return m[1], None
        return ("quoted", re.sub(r"\\(.)", r"\1", m[2] if m[2] is not None else m[3])) if m[4] is None else ("bare", m[4])

    def string(s: str) -> bytes:
        b = s.encode()
        return struct.pack(">H", len(b)) + b

    def value(kind, word) -> tuple:
        nonlocal at
        if kind == "quoted":
            return 8, string(word)
        if kind == "bare":
            if word in ("true", "false"):
                return 1, bytes([word == "true"])
            if m := re.fullmatch(r"([-+]?(?:\d+\.?\d*|\.\d+)(?:[eE][-+]?\d+)?)([bslfdBSLFD]?)", word):
                if m[2]:
                    t, how = SUFFIX[m[2].lower()]
                    return t, struct.pack(how, float(m[1]) if t > 4 else int(m[1]))
                return (6, struct.pack(">d", float(m[1]))) if "." in m[1] else (3, struct.pack(">i", int(m[1])))
            return 8, string(word)
        if kind == "{":
            out = b""
            kind, word = token()
            while kind != "}":
                if kind == ",":
                    kind, word = token()
                    continue
                assert token()[0] == ":", text[at - 20:at + 20]
                t, payload = value(*token())
                out += bytes([t]) + string(word) + payload
                kind, word = token()
            return 10, out + b"\0"
        assert kind == "[", text[at - 20:at + 20]
        kind, word = token()
        if kind == "bare" and word in ("I", "L", "B") and text[at:at + 1] == ";":
            token()
            numbers = []
            while (it := token())[0] != "]":
                if it[0] == "bare":
                    numbers.append(int(it[1].rstrip("lLbB")))
            t, how = {"I": (11, "i"), "L": (12, "q"), "B": (7, "b")}[word]
            return t, struct.pack(f">i{len(numbers)}{how}", len(numbers), *numbers)
        items = []
        while kind != "]":
            if kind != ",":
                items.append(value(kind, word))
            kind, word = token()
        of = items[0][0] if items else 0
        assert all(t == of for t, _ in items), "a list of several types"
        return 9, bytes([of]) + struct.pack(">i", len(items)) + b"".join(p for _, p in items)

    return value(*token())


def template(version: int, state: str, block: str | None, entity: str | None) -> bytes:
    """One block and, if there is one, an entity above it."""
    if version >= 5006:     # (BlockStateFieldNamesFix)
        state = state.replace("{Name:", "{id:").replace(",Properties:", ",properties:")
    nbt = f",nbt:{block}" if block else ""
    who = f"{{pos:[0.5d,1d,0.5d],blockPos:[0,1,0],nbt:{entity}}}" if entity else ""
    return gzip.compress(b"\x0a\0\0" + tag(f"{{DataVersion:{version},size:[1,3,1],palette:[{state}],blocks:[{{pos:[0,0,0],state:0{nbt}}}],entities:[{who}]}}")[1], 1)


# ---------------------------------------------------------------------------------------------- the cases

def state(name: str, **properties) -> str:
    inside = ",".join(f'{k}:"{v}"' for k, v in properties.items())
    return f'{{Name:"minecraft:{name}"' + (f",Properties:{{{inside}}}}}" if inside else "}")


def text(s: str) -> str:
    """A text component as it was until 1.21.5: JSON in a string."""
    return "'" + json.dumps({"text": s}) + "'"


WALL = dict(up="true", waterlogged="false")
STONE = state("stone")
# What a block became: (version, state)
BLOCKS = [
    (2200, state("bee_hive", facing="north", honey_level=3)), (2500, state("cobblestone_wall", north="true", east="false", south="true", west="false", **WALL)),
    (2504, state("cobblestone_wall", north="tall", east="none", south="low", west="none", **WALL)),
    (2507, state("warped_fungi")), (2517, state("jigsaw", facing="up")), (2517, state("jigsaw", facing="west")),
    (2527, state("soul_fire_torch")), (2527, state("soul_fire_wall_torch", facing="east")), (2527, state("soul_fire_lantern", hanging="true")),
    (2530, state("redstone_wire", north="none", east="none", south="none", west="none", power=0)),
    (2530, state("redstone_wire", north="side", east="none", south="none", west="none", power=0)),
    (2530, state("redstone_wire", north="none", east="up", south="none", west="none", power=0)),
    (2530, state("redstone_wire", north="side", east="side", south="none", west="none", power=0)),
    (2678, state("cauldron", level=0)), (2678, state("cauldron", level=2)), (2679, state("grass_path")),
    (2689, state("weathered_cut_copper_stairs", facing="north", half="top", shape="straight", waterlogged="false")),
    (2689, state("waxed_semi_weathered_copper")), (2689, state("semi_weathered_copper_block")), (2690, state("waxed_copper")),
    (2695, state("grimstone_tile_slab", type="top", waterlogged="false")), (2695, state("chiseled_grimstone")),
    (2699, state("cave_vines_head", age=5, berries="true")), (2699, state("cave_vines_body", berries="true")),
    (2716, state("azalea_leaves_flowers", distance=1, persistent="true")), (3691, state("grass")), (1952, state("grass")),
    (4293, state("creaking_heart", active="true", axis="y", natural="false")), (4293, state("creaking_heart", active="false", axis="x", natural="true")),
    (4304, state("test_block", test_block_mode="fail")), (4540, state("chain", axis="x", waterlogged="false")), (5005, state("oak_stairs", facing="west", half="top", shape="straight", waterlogged="false")),
]

SIDE = '{messages:[%s,%s,%s,%s],color:"%s",has_glowing_text:%s%s}'


def sign(n: int, **more) -> str:
    lines = ",".join(f"Text{i}:" + text(f"line {i}") for i in range(1, 5))
    return f'{{id:"minecraft:sign",{lines},Color:"red",GlowingText:1b' + "".join(f",{k}:{v}" for k, v in more.items()) + "}"


SIGN = state("oak_sign", rotation=0, waterlogged="false")
CHEST = state("chest", facing="north", type="single", waterlogged="false")
FURNACE = state("furnace", facing="north", lit="false")
BANNER = state("white_banner", rotation=0)
SPAWNER = state("spawner")
SKULL = state("player_head", rotation=0)
TRIAL = state("trial_spawner", trial_spawner_state="inactive", ominous="false")
OMINOUS = '\'{"color":"gold","translate":"block.minecraft.%s_banner"}\''
KEY = 'loot_tables_to_eject:[{data:"minecraft:spawners/ominous/trial_chamber/key",weight:3},{data:"minecraft:spawners/ominous/trial_chamber/consumables",weight:7}]'
# (what it shows, version, state, the block entity)
BLOCK_ENTITIES = [
    ("an ominous banner", 1952, BANNER, '{id:"minecraft:banner",CustomName:' + OMINOUS % "illager" + ',Patterns:[{Pattern:"mr",Color:9},{Pattern:"bs",Color:8},{Pattern:"xx",Color:15}]}'),
    ("an ominous banner of 1.20.5", 3824, BANNER, '{id:"minecraft:banner",CustomName:' + OMINOUS % "ominous" + ',patterns:[{pattern:"minecraft:rhombus",color:"cyan"}]}'),
    ("an ominous banner of 1.21", 4053, BANNER, '{id:"minecraft:banner",components:{"minecraft:item_name":' + OMINOUS % "ominous" + ',"minecraft:hide_additional_tooltip":{}}}'),
    ("a banner that somebody named", 3465, BANNER, '{id:"minecraft:banner",CustomName:' + text("Mine") + ",Patterns:[]}"),
    ("a furnace that has smelted", 2500, FURNACE, '{id:"minecraft:furnace",BurnTime:200s,CookTime:30s,CookTimeTotal:200s,RecipesUsedSize:2,RecipeLocation0:"minecraft:glass",RecipeAmount0:3,'
     'RecipeLocation1:"minecraft:iron_ingot",RecipeAmount1:0,Items:[{Slot:0b,id:"minecraft:sand",Count:4b}]}'),
    ("a smoker", 4180, state("smoker", facing="north", lit="false"), '{id:"minecraft:smoker",BurnTime:20s,CookTime:5s,CookTimeTotal:100s,RecipesUsed:{"minecraft:cooked_beef_from_smoking":2},Items:[]}'),
    ("a conduit", 2513, state("conduit", waterlogged="true"), '{id:"minecraft:conduit",target_uuid:{M:1234567890123L,L:-987654321L}}'),
    ("a skull with its owner", 2513, SKULL, '{id:"minecraft:skull",Owner:{Id:"f7c77d99-9f15-4a66-a87d-c4a51ef30d19",Name:"hypixel",Properties:{textures:[{Value:"eyJ0ZXh0dXJlcyI6e319"}]}}}'),
    ("a skull of 1.20.1", 3465, SKULL, '{id:"minecraft:skull",SkullOwner:{Id:[I;1,2,3,4],Name:"hypixel",Properties:{textures:[{Value:"eyJ0ZXh0dXJlcyI6e319",Signature:"abc"}]}},note_block_sound:"minecraft:block.bell.use"}'),
    ("a skull with a name alone", 3465, SKULL, '{id:"minecraft:skull",ExtraType:"hypixel"}'),
    ("a skull whose owner has a bad name", 3465, SKULL, '{id:"minecraft:skull",SkullOwner:{Id:[I;1,2,3,4],Name:"no such player at all"}}'),
    ("a jigsaw", 2517, state("jigsaw", facing="north"), '{id:"minecraft:jigsaw",attachement_type:"minecraft:bottom",target_pool:"minecraft:village/plains/houses",final_state:"minecraft:grass_path"}'),
    ("a jigsaw that becomes a state", 2694, state("jigsaw", orientation="north_up"), '{id:"minecraft:jigsaw",name:"minecraft:a",target:"minecraft:b",pool:"minecraft:empty",joint:"rollable",final_state:"minecraft:grimstone_stairs[facing=east]"}'),
    ("a sign of 1.14", 1952, SIGN, sign(4)), ("a sign of 1.18", 3000, SIGN, sign(4, FilteredText1=text("***"), FilteredText2=text("line 2"))),
    ("a sign of 1.20", 3438, SIGN, sign(4, FilteredText2=text("***"))),
    ("a sign without a line", 3465 - 30, SIGN, '{id:"minecraft:sign",Text1:' + text("alone") + "}"),
    ("a sign with a list for a text", 3400, SIGN, '{id:"minecraft:sign",Text1:\'["",{"text":"a","bold":true},"b"]\',Text2:\'"plain"\',Text3:"no json",Text4:\'\'}'),
    ("a sign that is clicked", 3400, SIGN, '{id:"minecraft:sign",Text1:\'{"text":"go","clickEvent":{"action":"run_command","value":"/say hi"},"hoverEvent":{"action":"show_text","value":"hey"}}\'}'),
    ("a hanging sign", 3438, state("oak_hanging_sign", rotation=0, attached="false", waterlogged="false"), sign(4).replace("minecraft:sign", "minecraft:hanging_sign")),
    ("a sign of two sides", 3500, SIGN, '{id:"minecraft:sign",is_waxed:1b,front_text:' + SIDE % (text("a"), text("b"), text("c"), text(""), "black", "0b", "") + ",back_text:" +
     SIDE % (text("1"), text("2"), text(""), text(""), "blue", "1b", ",filtered_messages:[%s,%s,%s,%s]" % (text(""), text(""), text(""), text(""))) + "}"),
    ("a sign of 26.2", 4900, SIGN, '{id:"minecraft:sign",is_waxed:0b,front_text:{messages:["a","b","",""],color:"black",has_glowing_text:0b},back_text:{messages:["","","",""],color:"black",has_glowing_text:0b}}'),
    ("a spawner of 1.14", 1952, SPAWNER, '{id:"minecraft:mob_spawner",Delay:20s,MinSpawnDelay:200s,MaxSpawnDelay:800s,SpawnCount:4s,SpawnRange:4s,SpawnData:{id:"minecraft:zombie_pigman"},'
     'SpawnPotentials:[{Entity:{id:"minecraft:zombie_pigman"},Weight:2},{Entity:{id:"minecraft:cow",CustomName:' + text("Bessie") + "},Weight:1}]}"),
    ("a spawner of 1.17", 2730, SPAWNER, '{id:"minecraft:mob_spawner",SpawnData:{id:"minecraft:skeleton",HandItems:[{id:"minecraft:bow",Count:1b,tag:{Damage:3}},{}],HandDropChances:[0f,0.085f]},SpawnPotentials:[]}'),
    ("a spawner with an entity that is none", 2730, SPAWNER, '{id:"minecraft:mob_spawner",SpawnData:{id:"other:thing"},SpawnPotentials:[{Entity:{id:"minecraft:pig"},Weight:1},{Entity:{id:"other:thing"},Weight:1}]}'),
    ("a spawner of 1.20", 3465, SPAWNER, '{id:"minecraft:mob_spawner",SpawnData:{entity:{id:"minecraft:horse",ArmorItem:{id:"minecraft:iron_horse_armor",Count:1b}}},SpawnPotentials:[{weight:1,data:{entity:{id:"minecraft:tnt",Fuse:20s}}}]}'),
    ("a sculk sensor", 3080, state("sculk_sensor", power=0, sculk_sensor_phase="inactive", waterlogged="false"), '{id:"minecraft:sculk_sensor",last_vibration_frequency:3,listener:{event_delay:4,'
     'event:{game_event:"minecraft:ring_bell",distance:3.0f,pos:[1.0d,2.0d,3.0d],entity:0}}}'),
    ("a beacon", 3567, state("beacon"), '{id:"minecraft:beacon",Primary:1,Secondary:10,Levels:4,Lock:"key",CustomName:' + text("Light") + "}"),
    ("suspicious sand", 3437, state("suspicious_sand", dusted=0), '{id:"minecraft:suspicious_sand",loot_table:"minecraft:archaeology/desert_pyramid",loot_table_seed:77L}'),
    ("suspicious sand with a thing in it", 3832, state("suspicious_sand", dusted=0), '{id:"minecraft:brushable_block",item:{id:"minecraft:stick",count:1}}'),
    ("suspicious sand with nothing in it", 3832, state("suspicious_sand", dusted=0), '{id:"minecraft:brushable_block",item:{id:"minecraft:air",count:0}}'),
    ("a pot of 1.20", 3446, state("decorated_pot", facing="north", waterlogged="false", cracked="false"), '{id:"minecraft:decorated_pot",shards:["minecraft:archer_pottery_shard","minecraft:brick","minecraft:skull_pottery_shard","minecraft:brick"]}'),
    ("a pot of 1.19.4", 3437, state("decorated_pot", facing="north", waterlogged="false"), '{id:"minecraft:decorated_pot",shards:["minecraft:pottery_shard_archer","minecraft:brick","minecraft:brick","minecraft:pottery_shard_prize"]}'),
    ("a pot of 1.21", 3953, state("decorated_pot", facing="north", waterlogged="false", cracked="false"), '{id:"minecraft:decorated_pot",sherds:["minecraft:angler_pottery_sherd","minecraft:brick"],item:{id:"minecraft:emerald",count:3}}'),
    ("a hive with a bee", 2300, state("beehive", facing="north", honey_level=0), '{id:"minecraft:beehive",FlowerPos:{X:1,Y:-50,Z:3},Bees:[{MinOccupationTicks:600,TicksInHive:20,EntityData:{id:"minecraft:bee",HasNectar:1b,'
     'Health:9f,Attributes:[{Name:"generic.maxHealth",Base:10d}],CustomName:' + text("Buzz") + "}}]}"),
    ("a gateway", 3812, state("end_gateway"), '{id:"minecraft:end_gateway",Age:5L,ExactTeleport:1b,ExitPortal:{X:10,Y:60,Z:-3}}'),
    ("a jukebox", 3900, state("jukebox", has_record="true"), '{id:"minecraft:jukebox",IsPlaying:1b,TickCount:500L,RecordStartTick:400L,RecordItem:{id:"minecraft:music_disc_cat",count:1}}'),
    ("a jukebox of 1.16", 2586, state("jukebox", has_record="true"), '{id:"minecraft:jukebox",RecordItem:{id:"minecraft:music_disc_13",Count:1b}}'),
    ("a lectern", 3465, state("lectern", facing="north", has_book="true", powered="false"), '{id:"minecraft:lectern",Page:1,Book:{id:"minecraft:written_book",Count:1b,tag:{title:"T",author:"A",generation:1,resolved:1b,pages:[' + text("one") + "," + text("two") + "]}}}"),
    ("a chest that is locked", 4067, CHEST, '{id:"minecraft:chest",Lock:"a \\\\ b",Items:[]}'),
    ("a chest that is not locked", 4067, CHEST, '{id:"minecraft:chest",Lock:"",Items:[]}'),
    ("a chest with a broken lock", 4175, CHEST, '{id:"minecraft:chest",lock:{components:{"minecraft:custom_name":"\\"\\""}},Items:[]}'),
    ("a chest with its loot to come", 3465, CHEST, '{id:"minecraft:chest",LootTable:"minecraft:chests/simple_dungeon",LootTableSeed:12L,CustomName:' + text("Loot") + "}"),
    ("a trapped chest", 1976, state("trapped_chest", facing="north", type="single", waterlogged="false"), '{id:"minecraft:trapped_chest",Items:[{Slot:26b,id:"minecraft:grass_path",Count:64b}]}'),
    ("a command block", 4289, state("command_block", facing="north", conditional="false"), '{id:"minecraft:command_block",Command:"say hi",TrackOutput:1b,LastOutput:\'{"text":"x","italic":"true"}\',CustomName:' + text("@") + "}"),
    ("a campfire", 3465, state("campfire", facing="north", lit="true", signal_fire="false", waterlogged="false"), '{id:"minecraft:campfire",CookingTimes:[I;1,0,0,0],CookingTotalTimes:[I;600,0,0,0],Items:[{Slot:0b,id:"minecraft:beef",Count:1b}]}'),
    ("a bookshelf", 3465, state("chiseled_bookshelf", facing="north", **{f"slot_{i}_occupied": "true" if i == 1 else "false" for i in range(6)}), '{id:"minecraft:chiseled_bookshelf",last_interacted_slot:1,'
     'Items:[{Slot:1b,id:"minecraft:enchanted_book",Count:1b,tag:{StoredEnchantments:[{id:"minecraft:sweeping",lvl:3s}]}}]}'),
    ("a trial spawner of 1.20.5", 3824, TRIAL, '{id:"minecraft:trial_spawner",total_mobs:3f,simultaneous_mobs:1f,ticks_between_spawn:15,spawn_potentials:[{weight:1,data:{entity:{id:"minecraft:breeze"}}}],spawn_data:{entity:{id:"minecraft:breeze"}}}'),
    ("a trial spawner of the chambers", 4060, TRIAL, '{id:"minecraft:trial_spawner",normal_config:{simultaneous_mobs:3f,simultaneous_mobs_added_per_player:0.5f,spawn_potentials:[{data:{entity:{id:"minecraft:spider"}},weight:1}],ticks_between_spawn:20},'
     'ominous_config:{%s,simultaneous_mobs:4f,total_mobs:12f}}' % KEY),
    ("a trial spawner of the chambers, written whole", 4060, TRIAL, '{id:"minecraft:trial_spawner",normal_config:{simultaneous_mobs:3f,simultaneous_mobs_added_per_player:0.5f,spawn_potentials:[{data:{entity:{id:"minecraft:spider"}},weight:1}],ticks_between_spawn:20},'
     'ominous_config:{%s,simultaneous_mobs:4f,total_mobs:12f,simultaneous_mobs_added_per_player:0.5f,spawn_potentials:[{data:{entity:{id:"minecraft:spider"}},weight:1}],ticks_between_spawn:20}}' % KEY),
    ("a vault", 3820, state("vault", facing="north", ominous="false", vault_state="inactive"), '{id:"minecraft:vault",config:{key_item:{id:"minecraft:trial_key",count:1,components:{"minecraft:fire_resistant":{}}},loot_table:"minecraft:chests/trial_chambers/reward"},'
     'server_data:{items_to_eject:[{id:"minecraft:scute",count:1}]},shared_data:{display_item:{id:"minecraft:diamond",count:1}}}'),
    ("a bed", 4884, state("red_bed", facing="north", part="head", occupied="false"), '{id:"minecraft:bed"}'),
    ("a block entity of a mod", 3465, STONE, '{id:"other:thing",Items:[{id:"minecraft:grass",Count:1b}]}'),
    ("a block entity without an id", 3465, CHEST, '{Items:[{Slot:0b,id:"minecraft:grass",Count:1b}]}'),
]


def stack(name: str, tag_: str = "", count: str = "1b") -> str:
    return f'{{Slot:0b,id:"minecraft:{name}",Count:{count}' + (f",tag:{{{tag_}}}" if tag_ else "") + "}"


def new(name: str, components: str) -> str:
    return f'{{Slot:0b,id:"minecraft:{name}",count:1,components:{{{components}}}}}'


SWORD = 'AttributeModifiers:[{AttributeName:"generic.attackDamage",Name:"mine",Amount:5d,Operation:%s,UUIDMost:12L,UUIDLeast:34L,Slot:"mainhand"}]'
MODIFIER = 'AttributeModifiers:[%s]' % ",".join('{AttributeName:"minecraft:%s",Name:"%s",Amount:%sd,Operation:%d,UUID:[I;%s]}' % row for row in (
    ("generic.attack_damage", "Weapon modifier", 7, 0, "-880518445,1682722648,-1449951283,870694853"), ("generic.max_health", "Random spawn bonus", 1, 1, "1,2,3,4"),
    ("horse.jump_strength", "Random spawn bonus", 2, 1, "5,6,7,8"), ("player.block_interaction_range", "x", 3, 2, "9,10,11,12")))
# (what it shows, version, the stack): each in a barrel
ITEMS = [
    ("an ominous banner", 1947, stack("white_banner", "display:{Name:" + OMINOUS % "illager" + '},BlockEntityTag:{Patterns:[{Pattern:"mr",Color:9}]},HideFlags:32')),
    ("names that became others", 2200, stack("bee_hive")), ("...", 2507, stack("crimson_fungi")), ("... ", 2508, stack("zombie_pigman_spawn_egg")), ("...  ", 2527, stack("soul_fire_lantern")),
    ("...   ", 2689, stack("lightly_weathered_cut_copper_slab")), ("...    ", 2690, stack("exposed_copper_block")), ("...     ", 2695, stack("polished_grimstone_wall")),
    ("...      ", 2716, stack("azalea_leaves_flowers")), ("...       ", 3437, stack("pottery_shard_prize")), ("...        ", 3446, stack("heart_pottery_shard")), ("...         ", 3691, stack("grass", count="64b")),
    ("...          ", 3799, stack("scute")), ("...           ", 4540, new("chain", "")), ("...            ", 5011, new("woodland_explorer_map", "")),
    ("a sword of 1.14", 1952, stack("diamond_sword", SWORD % 0 + ",Damage:12,Enchantments:[{id:\"minecraft:sharpness\",lvl:5s},{id:\"sweeping\",lvl:2s},{id:\"minecraft:mending\",lvl:0s}],RepairCost:3")),
    ("a sword that hides all", 3465, stack("diamond_sword", MODIFIER + ',Unbreakable:1b,HideFlags:255,Damage:0,Enchantments:[{id:"minecraft:sharpness",lvl:300s}],CustomModelData:7,display:{Name:' + text("Edge") + ",Lore:[" + text("one") + ",'no json'," + text("two") + "]}")),
    ("modifiers of 1.20.6", 3944, new("stick", '"minecraft:attribute_modifiers":{show_in_tooltip:0b,modifiers:[{type:"minecraft:generic.armor",slot:"head",uuid:[I;1,2,3,4],name:"Random spawn bonus",amount:1d,operation:"add_value"},'
     '{type:"minecraft:generic.armor",slot:"head",uuid:[I;1,2,3,5],name:"Random spawn bonus",amount:2.5d,operation:"add_value"},{type:"minecraft:zombie.spawn_reinforcements",slot:"any",uuid:[I;1,2,3,6],name:"",amount:1d,operation:"add_value"}]}')),
    ("armor", 3465, stack("leather_helmet", 'display:{color:255},HideFlags:64,Trim:{material:"minecraft:iron",pattern:"minecraft:coast"}')),
    ("armor that hides a dye it has not", 3465, stack("leather_helmet", "HideFlags:64")),
    ("a glint of nothing", 3465, stack("stick", "Enchantments:[{}]")),
    ("a book of enchantments", 3465, stack("enchanted_book", 'StoredEnchantments:[{id:"minecraft:mending",lvl:1s}],HideFlags:32')),
    ("a potion", 3465, stack("potion", 'Potion:"minecraft:strong_healing",CustomPotionColor:123,CustomPotionEffects:[{Id:1,Amplifier:2b,Duration:100,Ambient:1b,ShowParticles:0b,ShowIcon:1b,HiddenEffect:{Id:1,Duration:400,Amplifier:0b}},{Id:99,Duration:5}]')),
    ("a potion of the dark", 3300, stack("splash_potion", "CustomPotionEffects:[{Id:33b,Duration:100,FactorCalculationData:{effect_changed_timestamp:300,padding_duration:22,factor_start:0f,factor_target:1f,factor_current:1f,factor_previous_frame:1f,had_effect_last_tick:1b}}]")),
    ("a potion of nothing", 3465, stack("lingering_potion", 'Potion:"minecraft:empty"')), ("a tipped arrow", 3465, stack("tipped_arrow", 'Potion:"minecraft:poison"')),
    ("a stew", 3465, stack("suspicious_stew", "Effects:[{EffectId:19,EffectDuration:200},{EffectId:16b}]")), ("a goat's horn", 3093, stack("goat_horn", "SoundVariant:3")),
    ("a book that is written in", 3465, stack("writable_book", 'pages:["first","second"],filtered_pages:{"1":"***"}')), ("a book of 1.18", 3000, stack("writable_book", 'pages:["first"],filtered_pages:{"0":"***"}')),
    ("a book", 3465, stack("written_book", 'title:"Title",filtered_title:"***",author:"Me",generation:2,resolved:1b,filtered_pages:{"1":' + text("***") + "},pages:[" + text("one") + ",'{\"text\":\"two\",\"clickEvent\":{\"action\":\"change_page\",\"value\":\"0\"}}']")),
    ("a compass", 3812, stack("compass", 'LodestonePos:{X:1,Y:2,Z:3},LodestoneDimension:"minecraft:the_nether",LodestoneTracked:0b')), ("a compass that lost it", 3819, new("compass", '"minecraft:lodestone_target":{pos:[I;1,2,3],dimension:"minecraft:overworld"}')),
    ("a rocket", 3465, stack("firework_rocket", "Fireworks:{Flight:2b,Explosions:[{Type:3b,Colors:[I;255,65280],FadeColors:[I;1],Trail:1b,Flicker:0b},{Type:9b,Colors:[I;1]}]}")),
    ("a star", 3465, stack("firework_star", "Explosion:{Type:1b,Colors:[I;16711680],Flicker:1b}")), ("a crossbow", 3465, stack("crossbow", 'Charged:1b,ChargedProjectiles:[{id:"minecraft:arrow",Count:1b},{id:"minecraft:tipped_arrow",Count:1b,tag:{Potion:"minecraft:slowness"}}]')),
    ("a crossbow that is not drawn", 3465, stack("crossbow", "Charged:0b,ChargedProjectiles:[]")), ("a bundle", 3465, stack("bundle", 'Items:[{id:"minecraft:grass",Count:3b}]')),
    ("a map of a mansion", 3465, stack("filled_map", 'map:3,display:{Name:\'{"translate":"filled_map.mansion"}\',MapColor:5393476},Decorations:[{id:"+",type:8b,x:100d,z:-200d,rot:180d},{id:"b",type:26b,x:1d,z:2d,rot:0d}]')),
    ("a map to a treasure", 5015, new("map", '"minecraft:item_name":{translate:"filled_map.buried_treasure"}')),
    ("a head", 3465, stack("player_head", 'SkullOwner:"hypixel"')), ("a head of 1.15", 2513, stack("player_head", 'SkullOwner:{Id:"f7c77d99-9f15-4a66-a87d-c4a51ef30d19",Properties:{textures:[{Value:"eyJ0ZXh0dXJlcyI6e319"}]}}')),
    ("a box with things in it", 3465, stack("shulker_box", 'BlockEntityTag:{id:"minecraft:shulker_box",Items:[{Slot:3b,id:"minecraft:potion",Count:1b,tag:{Potion:"minecraft:water"}},{Slot:4b,id:"minecraft:shulker_box",Count:1b,tag:{BlockEntityTag:{Items:[{Slot:0b,id:"minecraft:grass",Count:1b}]}}}]}')),
    ("a chest with loot and a lock", 3465, stack("chest", 'BlockEntityTag:{LootTable:"minecraft:chests/igloo_chest",LootTableSeed:5L,Lock:"key",Other:1b}')), ("a pot", 3465, stack("decorated_pot", 'BlockEntityTag:{id:"minecraft:decorated_pot",sherds:["minecraft:heart_pottery_sherd","minecraft:brick","minecraft:brick","minecraft:brick"]}')),
    ("a shield", 3465, stack("shield", 'BlockEntityTag:{Base:11,Patterns:[{Pattern:"flo",Color:0}],id:"minecraft:banner"}')), ("a hive", 3465, stack("beehive", 'BlockEntityTag:{Bees:[{MinOccupationTicks:1,TicksInHive:2,EntityData:{id:"minecraft:bee",HurtBy:[I;1,2,3,4]}}]},BlockStateTag:{honey_level:"5"}')),
    ("a state in a stack", 3465, stack("oak_stairs", 'BlockStateTag:{waterlogged:1b,half:"top"}')), ("what may be broken", 3465, stack("iron_pickaxe", 'CanDestroy:["minecraft:stone","#minecraft:logs","minecraft:oak_stairs[facing=north,half = top]"],CanPlaceOn:["grass"],HideFlags:8')),
    ("what may be broken by 1.21", 4306, new("stick", '"minecraft:can_break":{predicates:[{blocks:"minecraft:stone"}],show_in_tooltip:0b},"minecraft:can_place_on":{predicates:[{blocks:["minecraft:dirt"]}]}')),
    ("a stand with arms", 3465, stack("armor_stand", "EntityTag:{ShowArms:1b,HandItems:[{id:\"minecraft:grass\",Count:1b},{}]}")), ("an egg", 3208, stack("pig_spawn_egg", 'EntityTag:{id:"minecraft:cow"}')),
    ("an egg of nothing known", 3208, stack("pig_spawn_egg", 'EntityTag:{id:"minecraft:tnt"}')), ("a bucket", 3465, stack("axolotl_bucket", "Variant:3,Age:0,Health:14f,NoAI:1b")), ("a bucket of fish", 3465, stack("tropical_fish_bucket", "BucketVariantTag:117506305")),
    ("a painting", 3465, stack("painting", 'EntityTag:{id:"minecraft:painting",variant:"minecraft:kebab"}')), ("a debug stick", 3465, stack("debug_stick", 'DebugProperty:{"minecraft:oak_stairs":"half"}')),
    ("what nobody knows", 3465, stack("stick", "mine:{a:1,b:[1,2]},display:{Name:" + text("S") + ",other:1}")), ("a name in another language", 3465, stack("stick", "display:{LocName:\"item.minecraft.stick\"}")),
    ("food of 1.21", 4058, new("apple", '"minecraft:food":{nutrition:1,saturation:0.5f,can_always_eat:1b,eat_seconds:2f,using_converts_to:{id:"minecraft:bowl",count:1},effects:[{effect:{id:"minecraft:speed",duration:40},probability:0.5f}]},"minecraft:fire_resistant":{}')),
    ("components of 1.21.1", 4058, new("diamond_helmet", '"minecraft:lock":"key","minecraft:custom_model_data":5,"minecraft:rarity":"epic","minecraft:hide_tooltip":{},"minecraft:enchantments":{levels:{"minecraft:protection":4},show_in_tooltip:0b}')),
    ("a lock that is none", 4175, new("chest", '"minecraft:lock":{components:{"minecraft:custom_name":"\\"\\""}}')), ("what is worn", 4174, new("stick", '"minecraft:equippable":{slot:"head",model:"minecraft:iron"},"minecraft:custom_model_data":3')),
    ("a song", 4306, new("stick", '"minecraft:jukebox_playable":{song:"minecraft:cat",show_in_tooltip:0b},"minecraft:dyed_color":{rgb:5,show_in_tooltip:0b},"minecraft:unbreakable":{show_in_tooltip:0b}')),
    ("a trident that is drunk", 4648, new("stick", '"minecraft:consumable":{animation:"spear"}')), ("an ominous banner of 1.21", 4053, new("white_banner", '"minecraft:item_name":' + OMINOUS % "ominous" + ',"minecraft:hide_additional_tooltip":{}')),
    ("a bed with a tag", 4884, new("red_bed", '"minecraft:block_entity_data":{id:"minecraft:bed",x:1}')), ("a tag's distance", 4887, new("stick", '"minecraft:attribute_modifiers":[{type:"minecraft:nameplate_distance",id:"minecraft:x",amount:1d,operation:"add_value"}]')),
    ("a pot of 26.2", 4995, new("decorated_pot", '"minecraft:pot_decorations":["minecraft:heart_pottery_sherd","minecraft:brick"]')), ("a swing", 5006, new("stick", '"minecraft:swing_animation":{type:"stab",duration:9}')),
    ("a map of 26.2", 5007, new("filled_map", '"minecraft:map_color":5,"minecraft:item_name":{translate:"filled_map.monument"},"minecraft:map_decorations":{"+":{type:"minecraft:monument",x:1d,z:2d,rotation:180f}}')),
    ("words with all in them", 4289, new("stick", '"minecraft:lore":[\'{"text":"a","bold":"TRUE","extra":[{"text":"b","italic":1,"hoverEvent":{"action":"show_item","contents":{"id":"minecraft:chain","count":2}}}]}\','
     '\'{"text":"c","hoverEvent":{"action":"show_entity","contents":{"type":"minecraft:pig","id":"f7c77d99-9f15-4a66-a87d-c4a51ef30d19","name":{"text":"Oink"}}}}\',\'{"text":"d","hoverEvent":{"action":"show_item","value":"{id:stone}"}}\','
     '\'{"text":"e","clickEvent":{"action":"open_url","value":"https://example.org/a"}}\',\'{"text":"f","clickEvent":{"action":"open_url","value":"ftp://x"}}\',\'{"text":"g","hoverEvent":{"action":"show_item","contents":"minecraft:stone"},"clickEvent":{"action":"suggest_command","value":"hi"}}\','
     '\'{"text":"h","clickEvent":{"action":"copy_to_clipboard","value":"v"}}\',\'{"translate":"%s and %s","with":[{"text":"x"},3,1.5]}\',\'{"text":"nulls","insertion":null}\',"{text:unquoted,color:red}",\'["i",["j"],7]\']')),
    ("a stack of nothing", 3465, '{Slot:0b,id:"minecraft:air",Count:0b}'), ("a stack without a count", 3465, '{Slot:0b,id:"minecraft:stone"}'), ("a stack without a namespace", 3465, '{Slot:0b,id:"stone",Count:2b}'),
    ("a stack of a mod", 3465, '{Slot:0b,id:"other:thing",Count:2b}'),
    ("what makes a sound nobody named", 5023, new("stick", '"minecraft:consumable":{},"minecraft:equippable":{slot:"head"}')),
    ("what makes one that is named", 5023, new("stick", '"minecraft:consumable":{sound:"minecraft:block.anvil.land"},"minecraft:equippable":{slot:"head",equip_sound:"minecraft:intentionally_empty",shearing_sound:"minecraft:block.anvil.land"}')),
    ("what makes none", 5136, new("stick", '"minecraft:consumable":{},"minecraft:equippable":{slot:"head"}')),
    ("what is taken off a stack", 4306, new("diamond_helmet", '"!minecraft:hide_tooltip":{},"!minecraft:enchantments":{},"!minecraft:lore":{}')),
    ("what is taken off one, by the name it had", 4063, new("netherite_helmet", '"!minecraft:fire_resistant":{},"minecraft:tooltip_display":{hidden_components:["minecraft:fire_resistant"]}')),
    ("a component without a namespace", 5006, new("stick", 'lore:["a"],"!max_stack_size":{},"minecraft:tooltip_display":{hidden_components:["lore"]}')),
]

STILL = "NoGravity:1b,NoAI:1b,Invulnerable:1b"
WEARS = 'ArmorItems:[{id:"minecraft:leather_boots",Count:1b,tag:{display:{color:255}}},{},{id:"minecraft:grass",Count:1b},{}],HandItems:[{id:"minecraft:bow",Count:1b,tag:{Damage:3}},{id:"minecraft:shield",Count:1b}],ArmorDropChances:[0.085f,0.085f,2f,0f],HandDropChances:[1f,0.085f]'
OFFERS = 'Offers:{Recipes:[{buy:{id:"minecraft:emerald",Count:3b},buyB:{id:"minecraft:air",Count:0b},sell:{id:"minecraft:grass",Count:1b},maxUses:5,uses:1,rewardExp:1b,xp:2,priceMultiplier:0.05f,specialPrice:0,demand:0}%s]}'
MORE = ',{buy:{id:"minecraft:emerald",Count:3b},buyB:{id:"minecraft:scute",Count:2b},sell:{id:"minecraft:stick",Count:1b},maxUses:5}' * 5
DATA = 'VillagerData:{type:"minecraft:plains",profession:"minecraft:farmer",level:%d}'
# (what it shows, version, the entity)
ENTITIES = [
    ("a villager of 1.14", 1954, f'{{id:"minecraft:villager",{STILL},{DATA % 1},' + OFFERS % MORE + ',Gossips:[{Type:"golem",Value:5},{Type:"trading",Value:3,TargetMost:12L,TargetLeast:34L}]}'),
    ("a villager's memory", 2504, f'{{id:"minecraft:villager",{STILL},{DATA % 2},Xp:20,Brain:{{memories:{{"minecraft:home":{{pos:[I;1,2,3],dimension:"minecraft:overworld"}}}}}},Attributes:[{{Name:"generic.followRange",Base:16d}},{{Name:"generic.maxHealth",Base:20d}}]}}'),
    ("a zombie villager", 1954, f'{{id:"minecraft:zombie_villager",{STILL},{DATA % 3},ConversionPlayerMost:5L,ConversionPlayerLeast:6L,ConversionTime:100}}'),
    ("a pigman", 2500, f'{{id:"minecraft:zombie_pigman",{STILL},HurtBy:"f7c77d99-9f15-4a66-a87d-c4a51ef30d19",Anger:20s,{WEARS}}}'), ("a snowball", 2510, '{id:"minecraft:snowball",NoGravity:1b,owner:{L:5L,M:6L}}'),
    ("an arrow", 2510, '{id:"minecraft:arrow",NoGravity:1b,OwnerUUIDMost:7L,OwnerUUIDLeast:8L,player:1b,inGround:1b,inBlockState:{Name:"minecraft:grass_path"},damage:3d}'), ("an arrow of nobody", 2701, '{id:"minecraft:arrow",NoGravity:1b,player:0b,life:5s}'),
    ("a tipped arrow", 3465, '{id:"minecraft:arrow",NoGravity:1b,pickup:1b,Potion:"minecraft:poison",Color:5,CustomPotionEffects:[{Id:1,Duration:10}]}'), ("a spectral arrow", 3465, '{id:"minecraft:spectral_arrow",NoGravity:1b,Duration:100}'),
    ("a trident", 3465, '{id:"minecraft:trident",NoGravity:1b,DealtDamage:1b,Trident:{id:"minecraft:trident",Count:1b,tag:{Enchantments:[{id:"minecraft:loyalty",lvl:2s}]}}}'), ("a llama's spit", 2510, '{id:"minecraft:llama_spit",NoGravity:1b,Owner:{OwnerUUIDMost:3L,OwnerUUIDLeast:4L}}'),
    ("a potion that flies", 2510, '{id:"minecraft:potion",NoGravity:1b,Potion:{id:"minecraft:splash_potion",Count:1b,tag:{Potion:"minecraft:healing"}}}'), ("a lingering one", 4305, '{id:"minecraft:potion",NoGravity:1b,Item:{id:"minecraft:lingering_potion",count:1}}'),
    ("a wolf", 2513, f'{{id:"minecraft:wolf",{STILL},OwnerUUID:"f7c77d99-9f15-4a66-a87d-c4a51ef30d19",CollarColor:4b,Health:10f,LoveCauseMost:1L,LoveCauseLeast:2L,InLove:5,Attributes:[{{Name:"generic.maxHealth",Base:20d,Modifiers:[{{Name:"m",Amount:1d,Operation:0,UUIDMost:3L,UUIDLeast:4L}}]}}]}}'),
    ("a fox", 2513, f'{{id:"minecraft:fox",{STILL},Type:"snow",TrustedUUIDs:[{{M:1L,L:2L}}]}}'), ("an item", 2513, '{id:"minecraft:item",NoGravity:1b,Age:5s,Owner:{M:1L,L:2L},Thrower:{M:3L,L:4L},Item:{id:"minecraft:grass",Count:3b}}'),
    ("a cloud", 2513, '{id:"minecraft:area_effect_cloud",Radius:2f,Duration:500,Particle:"minecraft:dust 1.0 0.5 0.25 2.0",OwnerUUIDMost:1L,OwnerUUIDLeast:2L,Potion:"minecraft:poison",Color:7,Effects:[{Id:19b,Duration:100}]}'),
    ("a cloud of blocks", 3465, '{id:"minecraft:area_effect_cloud",Radius:2f,Duration:500,Particle:"block minecraft:oak_stairs[facing=east]"}'), ("a cloud of things", 3465, '{id:"minecraft:area_effect_cloud",Radius:2f,Duration:500,Particle:"minecraft:item minecraft:grass{Damage:1}"}'),
    ("a strider", 2528, f'{{id:"minecraft:strider",NoGravity:1b,NoAI:1b,Saddle:1b}}'), ("a shulker", 2534, f'{{id:"minecraft:shulker",NoAI:1b,Rotation:[90f,0f],Color:5b,Peek:0b,AttachFace:0b}}'),
    ("a cat", 3085, f'{{id:"minecraft:cat",{STILL},CatType:4}}'), ("a frog", 3086, f'{{id:"minecraft:frog",{STILL},Variant:2}}'), ("a painting", 3089, '{id:"minecraft:painting",Motive:"minecraft:kebab",Facing:2b,TileX:0,TileY:1,TileZ:0}'),
    ("a goat", 3092, f'{{id:"minecraft:goat",{STILL}}}'), ("a mob with effects", 3321, f'{{id:"minecraft:cow",{STILL},FallDistance:1.5f,ActiveEffects:[{{Id:10b,Duration:900,Amplifier:1b,Ambient:0b,ShowParticles:1b,ShowIcon:1b}}],CustomName:' + text("Cow") + "}"),
    ("a mooshroom", 3465, f'{{id:"minecraft:mooshroom",{STILL},Type:"brown",EffectId:16b,EffectDuration:200}}'), ("dynamite", 3465, '{id:"minecraft:tnt",NoGravity:1b,Fuse:77s}'), ("a cart of dynamite", 4172, '{id:"minecraft:tnt_minecart",NoGravity:1b,TNTFuse:60}'),
    ("a horse", 3465, f'{{id:"minecraft:horse",{STILL},Tame:1b,Variant:3,ArmorItem:{{id:"minecraft:iron_horse_armor",Count:1b}},SaddleItem:{{id:"minecraft:saddle",Count:1b}},ArmorItems:[{{}},{{}},{{id:"minecraft:iron_horse_armor",Count:1b}},{{}}]}}'),
    ("a llama", 3465, f'{{id:"minecraft:llama",{STILL},Tame:1b,ChestedHorse:1b,Strength:3,DecorItem:{{id:"minecraft:red_carpet",Count:1b}},Items:[{{Slot:2b,id:"minecraft:grass",Count:5b}},{{Slot:4b,id:"minecraft:stone",Count:1b}}],Attributes:[{{Name:"minecraft:generic.follow_range",Base:40d}}]}}'),
    ("a donkey", 3465, f'{{id:"minecraft:donkey",{STILL},Tame:1b,ChestedHorse:1b,SaddleItem:{{id:"minecraft:saddle",Count:1b}},Items:[{{Slot:2b,id:"minecraft:grass",Count:5b}}]}}'), ("a pig", 4299, f'{{id:"minecraft:pig",{STILL},Saddle:1b}}'),
    ("a bee", 3812, f'{{id:"minecraft:bee",{STILL},HivePos:{{X:1,Y:2,Z:3}},FlowerPos:{{X:4,Y:5,Z:6}},Attributes:[{{Name:"minecraft:generic.follow_range",Base:48d}},{{Name:"minecraft:generic.max_health",Base:10d}}]}}'),
    ("a crystal", 3812, '{id:"minecraft:end_crystal",ShowBottom:0b,BeamTarget:{X:1,Y:2,Z:3}}'), ("a trader", 3812, f'{{id:"minecraft:wandering_trader",{STILL},WanderTarget:{{X:1,Y:2,Z:3}},DespawnDelay:50}}'), ("a patrol", 3812, f'{{id:"minecraft:pillager",{STILL},PatrolTarget:{{X:1,Y:2,Z:3}},Patrolling:1b,Inventory:[{{id:"minecraft:scute",Count:1b}}]}}'),
    ("a boat", 4066, '{id:"minecraft:boat",NoGravity:1b,Type:"cherry"}'), ("a raft with a chest", 4066, '{id:"minecraft:chest_boat",NoGravity:1b,Type:"bamboo",Items:[{Slot:0b,id:"minecraft:chain",count:2}]}'), ("a boat of no wood", 3465, '{id:"minecraft:boat",NoGravity:1b,Type:"mud"}'),
    ("a salmon", 4080, f'{{id:"minecraft:salmon",{STILL},type:"small"}}'), ("a zombie that wears", 3465, f'{{id:"minecraft:zombie",{STILL},{WEARS},Attributes:[{{Name:"zombie.spawnReinforcements",Base:0.1d}},{{Name:"minecraft:generic.armor",Base:2d,Modifiers:[{{Name:"Random spawn bonus",Amount:0.5d,Operation:1,UUID:[I;1,2,3,4]}}]}}]}}'),
    ("a warden", 4186, f'{{id:"minecraft:warden",{STILL},attributes:[{{id:"minecraft:follow_range",base:16d}}]}}'), ("a vex", 4313, f'{{id:"minecraft:vex",{STILL},LifeTicks:50,BoundX:1,BoundY:2,BoundZ:3}}'), ("a phantom", 4313, f'{{id:"minecraft:phantom",{STILL},Size:3,AX:1,AY:2,AZ:3}}'),
    ("a turtle", 4313, f'{{id:"minecraft:turtle",{STILL},HomePosX:1,HomePosY:2,HomePosZ:3,TravelPosX:4,TravelPosY:5,TravelPosZ:6,HasEgg:1b}}'), ("a frame", 4313, '{id:"minecraft:item_frame",Facing:1b,Fixed:1b,TileX:0,TileY:1,TileZ:0,Item:{id:"minecraft:map",count:1}}'),
    ("a frame of 1.18", 2975, '{id:"minecraft:glow_item_frame",Facing:1b,Fixed:1b,TileX:0,TileY:1,TileZ:0,ItemRotation:3b,Item:{id:"minecraft:grass",Count:1b}}'), ("a stand", 2975, f'{{id:"minecraft:armor_stand",{STILL},Pose:{{Head:[10f,0f,0f]}},{WEARS}}}'),
    ("a golem of copper", 4534, f'{{id:"minecraft:copper_golem",{STILL},weather_state:2}}'), ("a villager of 26.1", 4700, f'{{id:"minecraft:villager",{STILL},{DATA % 2}}}'), ("sand that falls", 3465, '{id:"minecraft:falling_block",NoGravity:1b,Time:5,BlockState:{Name:"minecraft:grass_path"}}'),
    ("an enderman", 3465, f'{{id:"minecraft:enderman",{STILL},carriedBlockState:{{Name:"minecraft:grass"}}}}'), ("a cart with a spawner", 2730, '{id:"minecraft:spawner_minecart",NoGravity:1b,SpawnData:{id:"minecraft:pig"},SpawnPotentials:[{Entity:{id:"minecraft:pig"},Weight:3}]}'),
    ("a cart with a hopper", 2730, '{id:"minecraft:hopper_minecart",NoGravity:1b,Items:[{Slot:0b,id:"minecraft:grass_path",Count:1b}],DisplayState:{Name:"minecraft:grass_path"},CustomDisplayTile:1b}'), ("who rides on whom", 3465, f'{{id:"minecraft:pig",{STILL},Passengers:[{{id:"minecraft:zombie",{STILL},{WEARS}}}]}}'),
    ("who rides on whom, and is none", 3465, f'{{id:"minecraft:pig",{STILL},Passengers:[{{id:"other:thing"}},{{id:"minecraft:zombie",{STILL},{WEARS}}}]}}'), ("a text", 4289, "{id:\"minecraft:text_display\",text:'{\"text\":\"a\",\"extra\":[\"b\"]}',background:5}"),
    ("a leash", 3812, f'{{id:"minecraft:cow",{STILL},Leash:{{X:1,Y:2,Z:3}}}}'),
    ("who has a colour in the locator bar", 4423, f'{{id:"minecraft:cow",{STILL},locator_bar_icon:{{color:255}}}}'), ("who wears what makes a sound", 5023, f'{{id:"minecraft:zombie",{STILL},equipment:{{mainhand:{{id:"minecraft:apple",count:1,components:{{"minecraft:consumable":{{}}}}}}}}}}'),
    ("a ball of ice before there was one", 5023, '{id:"minecraft:ice_ball",NoGravity:1b}'), ("a frostbite before there was one", 5023, f'{{id:"minecraft:frostbite",{STILL}}}'),
]


def cases() -> list[tuple]:
    """(part, what it shows, the template's name, its bytes, whether it has a block entity, an entity)"""
    out = []
    for i, (version, s) in enumerate(BLOCKS):
        name = re.search(r'Name:"minecraft:(\w+)', s)[1] + "".join(re.findall(r'(?<=[{,])(\w+:"\w+")(?=[,}])', s.split("Properties:", 1)[1])) if "Properties" in s else re.search(r"minecraft:(\w+)", s)[1]
        out.append(("upgrade_blocks", f"{version} {name}", f"block_{i}", template(version, s, None, None), False, False))
    for i, (what, version, s, block) in enumerate(BLOCK_ENTITIES):
        out.append(("upgrade_block_entities", what, f"be_{i}", template(version, s, block, None), True, False))
    barrel = state("barrel", facing="up", open="false")
    for i, (what, version, it) in enumerate(ITEMS):
        out.append(("upgrade_items", what, f"item_{i}", template(version, barrel, f'{{id:"minecraft:barrel",Items:[{it}]}}', None), True, False))
    for i, (what, version, entity) in enumerate(ENTITIES):
        out.append(("upgrade_entities", what, f"entity_{i}", template(version, STONE, None, '{Tags:["upgrade"],' + entity[1:]), False, True))
    assert len({(c[0], c[1]) for c in out}) == len(out), "a case of the same name twice"
    return out


# ---------------------------------------------------------------------------------------------- what stands there

def folder() -> Path:
    """Of the world this recording is of (as record_steps/packs.py finds it)."""
    out, console = Path(sys.argv[3]), Path(sys.argv[6])
    ours, theirs = out.parent / "world", VANILLA / f"compare-probe-{console.stem}"
    return (theirs if theirs.is_dir() and "vanilla" in out.name else ours) / "generated" / "upgrade" / "structure"


def words(v) -> str:
    if isinstance(v, str):
        return v
    if isinstance(v, list):
        return "".join(words(x) for x in v)
    return str(v.get("text", "")) + "".join(words(x) for x in v.get("extra", [])) + "".join(words(x) for x in v.get("with", [])) if isinstance(v, dict) else str(v)


def in_order(text: str) -> str:
    """A tag as `/data get` writes it, each compound's entries by their names. Vanilla's own order is a draw where two share a place in a map: what
    lies in it was laid there out of one that goes by where its keys are in memory (DataComponentPatch, DropChances), or by the salt of the run (Map.copyOf)."""
    at = text.find("{")
    if at < 0:
        return text
    head, i = text[:at], at

    def value() -> str:
        nonlocal i
        while text[i] == " ":
            i += 1
        if text[i] not in "{[":
            m = re.compile(r'"(?:[^"\\]|\\.)*"|\'(?:[^\'\\]|\\.)*\'|[^,;{}\[\] ]+').match(text, i)
            i = m.end()
            return m[0]
        opens, i, parts = text[i], i + 1, []
        closes = "}" if opens == "{" else "]"
        while text[i] != closes:
            key = ""
            if opens == "{":
                m = re.compile(r'("(?:[^"\\]|\\.)*"|[^":,{}\[\] ]+): ').match(text, i)
                key, i = m[0], m.end()
            parts.append(key + value())
            while text[i] in ",; ":
                i += 1
        i += 1
        return opens + ", ".join(sorted(parts) if opens == "{" else parts) + closes
    return head + value() + text[i:]


def told(p, mark: int):
    """The state of the block that A was last told of since, or none. (The updates are in the probe's log, not in the client's model.)"""
    state_ = None
    for name, data in p.a.log[mark:]:
        if name == "block_update":
            pos, now = mc.parse_block_update(mc.Reader(bytes.fromhex(data)))
            state_ = now if pos == p.at(4, 0, 4) else state_
        elif name == "section_blocks_update":
            state_ = mc.parse_section_blocks_update(mc.Reader(bytes.fromhex(data))).get(p.at(4, 0, 4), state_)
    return state_


def there(p, name: str, block: bool, entity: bool) -> dict:
    """The template is placed, asked for, and taken away."""
    mark = len(p.a.log)
    # ("strict": a wall's sides and a wire's are what the template says, and a sign that hangs on nothing hangs.)
    facts: dict = {"said": p.said(p.a, f"place template upgrade:{name} {p.w(4, 0, 4)} none none 1 0 strict")}
    if block:
        # (Placing it, vanilla draws a seed for the loot of what has a table: StructureTemplate.placeInWorld.)
        facts["block entity"] = in_order(re.sub(r"LootTableSeed: -?\d+L", "LootTableSeed: drawn", words(p.said(p.a, f"data get block {p.w(4, 0, 4)}"))))
    if entity:
        # (By its tag, for what the one before it dropped may lie there. Its own UUID is drawn as it is placed.)
        said = words(p.said(p.a, "data get entity @e[tag=upgrade,limit=1]"))
        facts["entity"] = in_order(re.sub(r"\bUUID: \[I;[^]]*\]", "UUID: drawn", said))
    # (What a client is told of a block goes out with a tick. A block entity and an entity were asked before one went by.)
    p.run(1)
    facts["block"] = told(p, mark)
    p.console("kill @e[type=!player]")
    p.console(f"fill {p.w(4, 0, 4)} {p.w(4, 2, 4)} air strict")
    p.run(1)
    return facts


def record(p) -> dict:
    out: dict = {}
    wanted = {part for part in PARTS if not p.only or p.only & {part}}
    at = folder()
    at.mkdir(parents=True, exist_ok=True)
    mine = os.environ.get("UPGRADE_FILES")
    files = mine and "upgrade_files" in wanted and "vanilla" in Path(sys.argv[3]).name
    p.console("kill @e[type=!player]")
    p.console("difficulty easy")        # (or a zombie is none)
    for part, what, name, data, block, entity in cases():
        if part not in wanted and not files:
            continue
        (at / f"{name}.nbt").write_bytes(data)
        facts = there(p, name, block, entity)
        if part in wanted:
            out.setdefault(part, []).append((what, facts))
        if files:
            (at / f"{name}_now.nbt").write_bytes((Path(mine) / f"{name}.nbt").read_bytes())
            now = there(p, f"{name}_now", block, entity)
            other = {k: {"old": facts[k], "ours": now[k]} for k in facts if k != "said" and facts[k] != now[k]}
            if other:
                out.setdefault("upgrade_files", []).append((f"{part[8:]}: {what}", other))
    p.console("difficulty peaceful")
    if "upgrade_files" in wanted:
        out.setdefault("upgrade_files", []).append(("all of them", {"asked": True}))
    return out


if __name__ == "__main__" and sys.argv[1:2] == ["write"]:
    to = Path(sys.argv[2])
    to.mkdir(parents=True, exist_ok=True)
    for _, _, name_, data_, _, _ in cases():
        (to / f"{name_}.nbt").write_bytes(data_)
    print(len(cases()), "templates")
