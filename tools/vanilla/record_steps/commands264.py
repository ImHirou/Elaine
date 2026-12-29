# SPDX-License-Identifier: GPL-3.0-or-later
"""What 26.4 made of commands (docs/conventions/commands.md): what an argument looks up as it is read, loot that is held against the
context it is named for, effects and tags of them, `^ ^`, times, slots that are none, the look of a mob that a command has turned. What
stands in a function is in tests/integration/scenarios/commands264.py."""
from .loot import played

PARTS = {"c264_names", "c264_loot", "c264_effects", "c264_ground", "c264_slots", "c264_look"}


def names(p) -> list:
    out: list = []
    played(p, out, [
        "advancement grant @s only no:such", "advancement grant Nobody only no:such", "advancement grant Nobody only story/root", "advancement revoke @s from",
        "advancement grant @s only story/root nothing", "recipe give @s no:such", "recipe give @s repair_item", "recipe give Nobody no:such", "recipe take @s Stick",
        "locate structure no:such", "locate structure #no:such", "locate structure #", "locate structure Village", "locate structure #Village", "locate structure", "place structure no:such", "place jigsaw no:such a:b 1",
        "place structure", "place template no:such", "test run no_such_*", "test verify no:such", "test locate no:such", "test run *:none 1 true 4", "test run *:none 1 true -1",
        "test run *:none 1 true 3"])
    return out


def loot(p) -> list:
    out: list = []
    p.console("clear @a")
    never = "{type:killed_by_player}"
    takes, level = "{type:copy_name,source:attacker%s}", "{type:enchantment_level,amount:1}"
    entry = "{pools:[{rolls:1,entries:[{%s}]%s}]}"
    modifier = "modifier:" + takes % ""
    score = "{type:score,target:{type:context,target:%s},score:none,fallback:4}"
    p.console(f"item replace entity {p.a.name} weapon with stone")
    played(p, out, [
        "loot give @s loot minecraft:blocks/coal_ore", "loot give @s loot minecraft:blocks/stone", "loot give @s loot minecraft:entities/zombie",
        "loot give @s fish minecraft:entities/zombie ~ ~ ~", "loot give @s loot minecraft:gameplay/piglin_bartering extra",
        "item modify entity @s weapon " + takes % "", "item modify entity @s weapon " + takes % (",condition:" + never),
        "item modify entity @s weapon " + takes % (",condition:{type:inverted,term:" + never + "}"),
        "item modify entity @s weapon " + takes % (",condition:{type:any_of,terms:[" + never + ",{type:weather_check,raining:true}]}"),
        "item modify entity @s weapon " + takes % (",condition:{type:all_of,terms:[{type:weather_check,raining:true}," + never + "]}"),
        "item modify entity @s weapon " + takes % ",condition:{type:inverted,term:{type:survives_explosion}}",
        "loot give @s loot " + entry % (f"type:item,name:stone,condition:{never},{modifier}", ""),
        "loot give @s loot " + entry % (f"type:group,children:[{{type:item,name:stone}}],condition:{never},{modifier}", ""),
        "loot give @s loot " + entry % (f"type:item,name:stone,{modifier}", f",condition:{never}"),
        "execute if predicate " + never, "execute if predicate {type:match_tool,predicate:{items:stone}}",
        "compute default float " + level, f"compute default float {{type:conditional,condition:{never},on_true:{level},on_false:2}}",
        f"compute default float {{type:conditional,condition:{never},on_true:2,on_false:{level}}}",
        f"compute default float {{type:number_dispatcher,cases:[{{condition:{never},value:{level}}}],default:2}}",
        "compute entity @s integer " + score % "target_entity", "compute default integer " + score % "target_entity", "compute default integer " + score % "this",
        "compute block ~ ~-1 ~ integer " + score % "target_entity",
        "item replace entity @s hotbar.1 from entity @s {type:slot_range,source:attacker,slots:'weapon'}",
        "item replace entity @s hotbar.1 from entity @s {type:slot_range,source:this,slots:'weapon'}"])
    p.console("clear @a")
    return out


def effects(p) -> list:
    out: list = []
    pigs, all_of_them = "@e[type=pig,tag=c264]", "@e[tag=c264]"
    for i, kind in ((5, "pig"), (8, "pig"), (11, "marker")):
        p.console(f"summon {kind} {p.w(i, 0, 3)} {{Tags:[c264],NoAI:1b}}")
    p.run(2)
    played(p, out, [
        "effect give @s speed 60", "effect give @s speed 10", "effect clear @s haste", "effect clear @s speed", "effect clear @s speed", "effect clear @s",
        "effect give @s #no:such", "effect give @s no:such", "effect clear @s #no:such", f"effect give {pigs} speed 60", f"effect give {pigs} speed 10", f"effect give {all_of_them} haste 60 1",
        f"effect give {all_of_them} haste 5", f"effect clear {all_of_them} speed", f"effect clear {all_of_them} speed", f"effect clear {all_of_them}", f"effect clear {all_of_them}",
        "effect give @e[type=marker,tag=c264] speed", "effect clear @e[type=marker,tag=c264] speed", "effect clear @e[type=marker,tag=c264]", "effect give @a glowing 1", "effect clear @a glowing",
        "effect give @s instant_health", "effect give @s speed 0"])
    p.console("effect clear @a")
    p.console(f"kill {all_of_them}")
    p.run(2)
    return out


def ground(p) -> list:
    out: list = []
    at = f"execute positioned {p.w(0, 0, 0)} rotated 37 -70 run "
    played(p, out, [
        at + "forceload add ^ ^64", at + "forceload query ^ ^64", at + "forceload add ^20.5 ^-3.25 ^-20 ^", at + "forceload query ^20.5 ^-3.25", at + "forceload remove all", at + "forceload query ^",
        at + "forceload query ^ 5", at + "forceload query ~ ^5", at + "forceload query ^ ^x", "worldborder center ^ 5", "time set 0.5", "time set 1.5d", "time set 16777217", "time set 100000d",
        "time set 2147483648", "time set -1", "time add -2147483649", "time add -100000d", "time set 1x", "time set x", "weather clear 0.4", "schedule clear nothing:here", "time set 0"])
    return out


def slots(p) -> list:
    out: list = []
    p.console("clear @a")
    p.console(f"item replace entity {p.a.name} hotbar.0 with stone 5")
    p.console(f"item replace entity {p.a.name} hotbar.4 with apple 2")
    every = "{type:slot_range,slots:'hotbar.*'}"
    apple = "{type:filtered,item_filter:{items:apple},slot_source:%s}"
    first = "{type:limit_slots,limit:2,slot_source:%s}"
    has = f"data get entity {p.a.name} Inventory"
    for line in (
            "item modify entity @s hotbar.* {type:set_count,count:3}", "item modify entity @s hotbar.1 {type:discard}", "item modify entity @s horse.1 {type:discard}",
            "item modify entity @s hotbar.1 {type:set_item,item:diamond}",
            f"item replace entity @s {apple % (first % every)} with bone", f"item replace entity @s {first % (apple % every)} with bone",
            f"item fill entity @s {first % every} with arrow", f"item fill entity @a {first % every} with arrow", f"item fill entity @s [{first % every},{first % every}] with stick",
            "item replace entity @s hotbar.0 from entity @s {type:empty}", "item fill entity @s hotbar.0 from entity @s {type:empty}", "item override entity @s hotbar.0 from entity @s {type:empty}",
            "item override entity @s hotbar.* from entity @s {type:empty}"):
        played(p, out, [line])
        out.append((f"...what there is behind {line}", {"has": p.said(p.a, has)}))
    p.console("clear @a")
    return out


def look(p) -> list:
    out: list = []
    p.console(f"summon pig {p.w(5, 0, 5)} {{Tags:[c264],attributes:[{{id:'minecraft:movement_speed',base:0d}}],OnGround:1b,UUID:[I;2,6,4,1]}}")
    p.run(5)
    who = "@e[tag=c264,limit=1]"
    for line in (f"rotate {who} 90 45", f"rotate {who} facing ^ ^-9 ^1", f"tp {who} {p.w(5, 0, 5)} facing {p.w(5, -9, 6)}", f"tp {who} {p.w(5, 0, 5)} 10 50"):
        played(p, out, [line])
        for ticks in (0, 1, 1):     # (as it was turned, behind the tick that leaves it so, and the first tick of its own)
            p.run(ticks)
            bowed = p.said(p.a, f"execute if entity @e[tag=c264,x_rotation=40..90]")
            out.append((f"...does it look down behind {line}, tick {sum(1 for n, _ in out if n.endswith(line) or line in n and 'tick' in n)}", {"is": bowed}))
    p.console(f"kill {who}")
    p.run(2)
    return out


def record(p) -> dict:
    parts = {"c264_names": names, "c264_loot": loot, "c264_effects": effects, "c264_ground": ground, "c264_slots": slots, "c264_look": look}
    return {part: play(p) for part, play in parts.items() if not p.only or part in p.only}
