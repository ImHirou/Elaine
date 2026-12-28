# SPDX-License-Identifier: GPL-3.0-or-later
"""Loot tables, conditions, modifiers and numbers that a line writes out (docs/conventions/mining-and-loot.md, "Tables that are read
while the server runs"): /loot in each of its forms and what it answers, tables whose outcome is no matter of chance, /compute, and
item predicates of every kind in /clear and in a modifier. What a pack has under a name is packs.py's."""

PARTS = {"loot_seeds", "loot_command", "loot_tables", "loot_conditions", "loot_modifiers", "loot_numbers", "loot_items"}
SLOTS = "clear @s"


def words(v):
    """What a codec complains of is said in words of its own on either server: that it does is what is compared."""
    if isinstance(v, dict):
        if v.get("translate") in ("argument.resource_or_id.failed_to_parse", "arguments.item.component.malformed", "arguments.item.predicate.malformed"):
            return {"translate": v["translate"], "with": [*v["with"][:-1], "<words>"]}
        return {k: words(x) for k, x in v.items()}
    return [words(x) for x in v] if isinstance(v, list) else v


def played(p, out: list, lines) -> None:
    there = {name for name, _ in out}
    for line in lines:
        out.append((line if line not in there else line + " (again)", {"said": words(p.said(p.a, line))}))
        there.add(line)


def has(p) -> dict:
    """What lies in the operator's inventory, as the server saves it."""
    return {"has": words(p.said(p.a, f"data get entity {p.a.name} Inventory"))}


def item(name: str, more: str = "") -> str:
    return "{type:item,name:%s%s}" % (name, more and "," + more)


def table(*entries: str, more: str = "") -> str:
    """One pool for each of these entries."""
    return "{pools:[%s]%s}" % (",".join("{rolls:1,entries:[%s]}" % e for e in entries), more and "," + more)


def command(p) -> list:
    out: list = []
    chest, stone, far = p.w(4, 0, 3), p.w(6, 0, 3), p.w(8, 0, 3)
    p.console(f"setblock {chest} chest")
    p.console(f"setblock {stone} stone")
    three = table(item("stone", "modifier:{type:set_count,count:3}"), item("dirt"))
    played(p, out, (SLOTS, f"loot give @s loot {table(item('stone'))}", f"loot give @s loot {three}", "loot give @s loot {}", f"loot give @a loot {table(item('apple'))}",
                    "loot give @a[tag=nobody] loot {}", "loot give @s loot nothing:here", "loot give @s loot", "loot give @s loot {pools:7}", "loot give @s loot {",
                    "loot give @s loot minecraft:blocks/dirt", "loot give @s loot blocks/nonsense", "loot give @s loot \"minecraft:blocks/dirt\""))
    out.append(("given", has(p)))
    played(p, out, (f"loot insert {chest} loot {three}", f"loot insert {chest} loot {three}", f"loot insert {stone} loot {three}", f"loot insert {far} loot {three}",
                    f"data get block {chest} Items", f"loot replace block {chest} container.5 loot {three}", f"loot replace block {chest} container.5 4 loot {three}",
                    f"loot replace block {chest} container.27 loot {three}", f"loot replace block {chest} weapon loot {three}", f"loot replace block {chest} container.* loot {three}",
                    f"loot replace block {chest} nonsense loot {three}", f"loot replace block {chest} container.0 0 loot {three}",
                    f"loot replace block {chest} container.0 -1 loot {three}", f"data get block {chest} Items",
                    SLOTS, f"loot replace entity @s hotbar.3 loot {three}", f"loot replace entity @s hotbar.3 3 loot {three}", f"loot replace entity @s armor.head loot {three}",
                    f"loot replace entity @s armor.chest loot {three}", f"loot replace entity @s horse.chest loot {three}", f"loot replace entity @s mob.inventory.0 loot {three}"))
    out.append(("set", has(p)))
    silk = "diamond_pickaxe[enchantments={silk_touch:1}]"
    played(p, out, (SLOTS, f"loot give @s mine {stone}", f"loot give @s mine {stone} stick", f"loot give @s mine {stone} {silk}", f"loot give @s mine {stone} mainhand",
                    f"item replace entity @s weapon.offhand with {silk}", f"loot give @s mine {stone} offhand", f"loot give @s mine {far}", f"loot give @s mine {chest}",
                    f"loot give @s fish blocks/dirt {stone}", f"loot give @s fish blocks/dirt {stone} mainhand", f"loot give @s fish gameplay/nonsense {stone}",
                    f"loot spawn {far} loot {{}}"))
    p.console(f"setblock {far} shulker_box{{Items:[{{Slot:3b,id:\"minecraft:apple\",count:5}}]}}")
    played(p, out, (f"loot give @s mine {far} stick",))
    p.console(f"setblock {far} decorated_pot{{sherds:[\"minecraft:brick\",\"minecraft:arms_up_pottery_sherd\",\"minecraft:brick\",\"minecraft:brick\"]}}")
    played(p, out, (f"loot give @s mine {far} stick", f"loot give @s mine {far} diamond_sword"))
    p.console(f"setblock {far} air")
    p.console(f"summon cow {p.w(5, 0, 6)} {{NoAI:1b,Tags:[loot],DeathLootTable:\"minecraft:blocks/dirt\"}}")
    p.console(f"summon armor_stand {p.w(7, 0, 6)} {{Tags:[stand]}}")
    p.console(f"summon item {p.w(9, 0, 6)} {{Item:{{id:\"minecraft:stone\"}},Tags:[thing],PickupDelay:32767s}}")
    p.run(2)
    played(p, out, tuple(f"loot give @s kill @e[tag={tag},limit=1]" for tag in ("loot", "stand", "thing", "nobody")) + ("loot give @s kill @s", "loot give @s kill @e"))
    out.append(("mined, fished and killed", has(p)))
    p.console("kill @e[type=!player]")
    return out


def tables(p) -> list:
    """What entries and pools come to, where nothing is drawn or every draw comes to the same."""
    out: list = []
    no, yes = "condition:{type:killed_by_player}", "condition:{type:survives_explosion}"
    count = "modifier:{type:set_count,count:%s}"
    for name, text in (
            ("two pools", table(item("stone"), item("dirt"))), ("an empty entry", table("{type:empty}")), ("rolls of none", "{pools:[{rolls:0,entries:[%s]}]}" % item("stone")),
            ("three rolls", "{pools:[{rolls:3,entries:[%s]}]}" % item("stone")), ("no entries", "{pools:[{rolls:1,entries:[]}]}"),
            ("bonus rolls", "{pools:[{rolls:1,bonus_rolls:3.0,entries:[%s]}]}" % item("stone")),
            ("a pool on condition", "{pools:[{rolls:1,%s,entries:[%s]},{rolls:1,%s,entries:[%s]}]}" % (no, item("stone"), yes, item("dirt"))),
            ("conditions as a list", "{pools:[{rolls:1,condition:[{type:survives_explosion}],entries:[%s]}]}" % item("stone")),
            ("an entry on condition", table(item("stone", no), item("dirt", yes))),
            ("no weight", "{pools:[{rolls:1,entries:[%s]}]}" % item("stone", "weight:0")),
            ("alternatives", table("{type:alternatives,children:[%s,%s]}" % (item("stone", no), item("dirt")))),
            ("sequence, stopped", table("{type:sequence,children:[%s,%s]}" % (item("stone"), item("dirt", no)))),
            ("sequence, stopped at once", table("{type:sequence,children:[%s,%s]}" % (item("stone", no), item("dirt")))),
            ("group of one that may be", table("{type:group,children:[%s,%s]}" % (item("stone", no), item("dirt")))),
            ("a table in a table", table("{type:loot_table,value:%s}" % table(item("stone")))), ("a named one", table("{type:loot_table,value:\"minecraft:blocks/dirt\"}")),
            ("an unknown one", table("{type:loot_table,value:\"minecraft:nonsense\"}")), ("a tag, all of it", table("{type:tag,items:\"#minecraft:coals\",expand:false}")),
            ("nothing dynamic", table("{type:dynamic,name:\"minecraft:contents\"}")),
            ("more than a stack", table(item("ender_pearl", count % 40))), ("more than fits a sword", table(item("diamond_sword", count % 3))),
            ("a count of nought", table(item("stone", count % 0))), ("a count below", table(item("stone", count % -4))),
            ("modifiers in their order", "{modifier:{type:set_count,count:1,add:true},pools:[{rolls:1,modifier:{type:set_count,count:2,add:true},entries:[%s]}]}"
             % item("stone", count % 5)),
            ("a type", "{type:\"minecraft:chest\",pools:[{rolls:1,entries:[%s]}]}" % item("stone")), ("an unknown type", "{type:\"minecraft:nonsense\"}"),
            ("an unknown entry", table("{type:nonsense}")), ("no name", table("{type:item}")), ("no rolls", "{pools:[{entries:[]}]}"), ("air", table(item("air")))):
        p.said(p.a, SLOTS)
        out.append((name, {"said": words(p.said(p.a, f"loot give @s loot {text}")), **has(p)}))
    return out


def conditions(p) -> list:
    """Each condition in /compute: 1 where it holds. Of a context with nobody but who asks, with a block, with a cow."""
    out: list = []
    p.console("weather clear")
    log = p.w(4, 0, 3)
    p.console(f"setblock {log} chest[facing=south]{{CustomName:\"Mine\",Items:[{{Slot:0b,id:\"minecraft:apple\",count:5}}]}}")
    p.console(f"summon cow {p.w(6, 0, 3)} {{NoAI:1b,Tags:[c,d],Age:-9999,Health:4.0f,CustomName:\"Bo\",active_effects:[{{id:\"minecraft:speed\",amplifier:2b,duration:9999}}]}}")
    p.console("scoreboard objectives add coins dummy")
    p.console("scoreboard players set @e[tag=c] coins 7")
    p.console("team add reds")
    p.console("team join reds @e[tag=c]")
    p.said(p.a, SLOTS)
    p.said(p.a, "item replace entity @s weapon with diamond_sword[damage=5]")
    p.run(2)

    def ask(of: str, condition: str) -> None:
        text = "{type:conditional,condition:%s,on_true:1,on_false:0}" % condition
        out.append((f"{of}: {condition}", {"said": words(p.said(p.a, f"compute {of} integer {text}"))}))

    for condition in ("{type:killed_by_player}", "{type:survives_explosion}", "{type:inverted,term:{type:killed_by_player}}", "{type:all_of,terms:[]}", "{type:any_of,terms:[]}",
                      "{type:all_of,terms:[{type:survives_explosion},{type:killed_by_player}]}", "{type:any_of,terms:[{type:survives_explosion},{type:killed_by_player}]}",
                      "{type:random_chance,chance:1.0}", "{type:random_chance,chance:0.0}", "{type:weather_check,raining:false}", "{type:weather_check,raining:true}",
                      "{type:weather_check,thundering:false}", "{type:time_check,clock:overworld,value:{min:0}}", "{type:time_check,clock:overworld,period:24000,value:{min:24000}}",
                      "{type:int_value_check,value:3,test:{min:2,max:4}}", "{type:int_value_check,value:3,test:4}", "{type:float_value_check,value:0.5,test:{max:0.4}}",
                      "{type:match_tool}", "{type:match_tool,predicate:{}}", "{type:table_bonus,enchantment:fortune,chances:[1.0]}", "{type:table_bonus,enchantment:fortune,chances:[]}",
                      "{type:location_check}", "{type:location_check,predicate:{dimension:overworld}}", "{type:location_check,predicate:{dimension:the_nether}}",
                      "{type:location_check,predicate:{can_see_sky:true}}", "{type:location_check,offsetY:-1,predicate:{can_see_sky:true}}",
                      "{type:location_check,predicate:{light:{light:{min:0}}}}", "{type:location_check,predicate:{smokey:true}}",
                      "{type:location_check,offsetY:-1,predicate:{block:{blocks:grass_block}}}", "{type:location_check,predicate:{fluid:{fluids:water}}}",
                      "{type:location_check,predicate:{fluid:{}}}", "{type:location_check,predicate:{fluid:{state:{source:\"false\"}}}}", "{type:location_check,predicate:{structures:fortress}}", "{type:location_check,predicate:{position:{y:{max:-1000}}}}",
                      "{type:nonsense}", "{}", "\"minecraft:nonsense\"", "\"minecraft:tool/can_silk_touch\"", "{type:entity_properties,entity:nonsense}",
                      "{type:entity_scores,entity:this,scores:{coins:{min:0}}}", "{type:enchantment_active_check,active:false}"):
        ask("default", condition)
    for predicate in ("{}", "{entity_type:player}", "{entity_type:\"#undead\"}", "{equipment:{mainhand:{items:diamond_sword}}}", "{equipment:{mainhand:{items:\"#axes\"}}}",
                      "{equipment:{mainhand:{predicates:{damage:{damage:{min:5}}}}}}", "{slots:{\"hotbar.*\":{items:diamond_sword}}}", "{slots:{\"container.9\":{items:diamond_sword}}}",
                      "{\"type_specific/player\":{gamemode:[creative]}}", "{\"type_specific/player\":{gamemode:[survival]}}", "{\"type_specific/player\":{level:0}}",
                      "{\"type_specific/player\":{food:{level:{min:1}}}}", "{\"type_specific/player\":{input:{jump:true}}}", "{\"type_specific/player\":{input:{jump:false}}}",
                      "{\"type_specific/player\":{recipes:{\"minecraft:nonsense\":false}}}", "{\"type_specific/player\":{advancements:{\"minecraft:nonsense\":false}}}",
                      "{\"type_specific/player\":{stats:[{type:custom,stat:jump,value:0}]}}", "{\"type_specific/sheep\":{sheared:false}}", "{flags:{is_flying:false,is_sneaking:false}}",
                      "{vehicle:{}}", "{team:reds}", "{nonsense:{}}"):
        ask("default", "{type:entity_properties,entity:this,predicate:%s}" % predicate)
    for block in ("{}", "{blocks:chest}", "{blocks:\"#minecraft:logs\"}", "{state:{facing:south}}", "{state:{facing:north}}", "{state:{nonsense:1}}", "{blocks:[stone,chest]}",
                  "{nbt:{Items:[{count:5}]}}", "{nbt:{Items:[{count:6}]}}", "{components:{custom_name:\"Mine\"}}", "{predicates:{container:{items:{contains:[{items:apple}]}}}}",
                  "{predicates:{container:{items:{size:2}}}}"):
        ask(f"block {log}", "{type:match_block%s}" % (block[1:-1] and "," + block[1:-1]))
    for predicate in ("{}", "{entity_type:cow}", "{nbt:{Health:4.0f}}", "{nbt:{Health:5.0f}}", "{flags:{is_baby:true}}", "{flags:{is_on_fire:true}}", "{team:reds}", "{team:blues}",
                      "{effects:{speed:{}}}", "{effects:{speed:{amplifier:2}}}", "{effects:{speed:{amplifier:3}}}", "{effects:{slowness:{}}}", "{passenger:{}}", "{targeted_entity:{}}",
                      "{location:{dimension:overworld}}", "{stepping_on:{block:{blocks:grass_block}}}", "{distance:{absolute:{max:100}}}", "{distance:{horizontal:{min:100}}}",
                      "{entity_tags:{any_of:[c,x]}}", "{entity_tags:{all_of:[c,x]}}", "{entity_tags:{none_of:[x]}}", "{components:{\"cow/variant\":temperate}}",
                      "{components:{custom_name:\"Bo\"}}", "{movement:{speed:{max:0.5}}}", "{\"type_specific/cube_mob\":{size:1}}", "{\"type_specific/raider\":{has_raid:false}}"):
        ask("entity @e[tag=c,limit=1]", "{type:entity_properties,entity:target_entity,predicate:%s}" % predicate)
    ask("entity @e[tag=c,limit=1]", "{type:entity_scores,entity:target_entity,scores:{coins:7}}")
    ask("entity @e[tag=c,limit=1]", "{type:entity_scores,entity:target_entity,scores:{coins:{min:8}}}")
    p.console("kill @e[type=!player]")
    # Components of what is no stack: Entity.get of each class that has some, collectImplicitComponents of a sign and a command block.
    p.console(f"setblock {p.w(9, 0, 6)} stone")
    p.console(f"summon painting {p.w(8, 0, 6)} {{facing:1b,variant:\"minecraft:kebab\",Tags:[of_painting]}}")
    p.console(f"summon cushion {p.w(11, 0, 6)} {{Tags:[of_cushion]}}")
    p.console(f"summon area_effect_cloud {p.w(13, 0, 6)} {{Duration:2000,Tags:[of_cloud]}}")
    p.console(f"summon mannequin {p.w(15, 0, 6)} {{Tags:[of_mannequin]}}")
    p.console(f"summon sulfur_cube {p.w(17, 0, 6)} {{NoAI:1b,Tags:[of_cube],equipment:{{body:{{id:\"minecraft:dirt\"}}}}}}")
    p.run(2)
    for tag, its in (("painting", "painting/variant"), ("cushion", "cushion/color"), ("cloud", "potion_contents"), ("cloud", "potion_duration_scale"), ("mannequin", "profile"),
                     ("cube", "sulfur_cube_content"), ("cube", "painting/variant")):
        ask(f"entity @e[tag=of_{tag},limit=1]", "{type:entity_properties,entity:target_entity,predicate:{predicates:{\"%s\":{}}}}" % its)
    ask("entity @e[tag=of_painting,limit=1]", "{type:entity_properties,entity:target_entity,predicate:{components:{\"painting/variant\":kebab}}}")
    ask("entity @e[tag=of_cloud,limit=1]", "{type:entity_properties,entity:target_entity,predicate:{components:{potion_contents:{},potion_duration_scale:1.0f}}}")
    p.console("kill @e[type=!player]")
    for state, asked in (("oak_sign", ("sign_text_front", "sign_text_back", "waxed")), ("oak_sign{is_waxed:1b}", ("waxed",)), ("command_block{CustomName:\"Bo\"}", ("custom_name",)),
                         ("jukebox", ("container",)), ("campfire", ("container",)), ("ender_chest", ("container", "custom_name")), ("chest", ("container", "custom_name", "lock"))):
        p.console(f"setblock {log} air")
        p.console(f"setblock {log} {state}")
        for its in asked:
            out.append((f"{state}: {its}", {"said": words(p.said(p.a, "compute block %s integer {type:conditional,condition:{type:match_block,predicates:{\"%s\":{}}},on_true:1,"
                                                                      "on_false:0}" % (log, its)))}))
    for facing in ("north", "east", "south", "west", "up", "down"):
        p.console(f"setblock {log} air")
        p.console(f"setblock {log} barrel[facing={facing}]")
        for between in ("{min:north,max:east}", "{min:up}", "{max:south}"):
            out.append((f"{facing} is {between}", {"said": words(p.said(p.a, "compute block %s integer {type:conditional,condition:{type:match_block,state:{facing:%s}},on_true:1,"
                                                                        "on_false:0}" % (log, between)))}))
    p.console(f"setblock {log} air")
    return out


def modifiers(p) -> list:
    """What a modifier makes of what is held, where nothing of it is chance: the stack as it is saved."""
    out: list = []
    p.console("scoreboard objectives add coins dummy")
    p.console(f"scoreboard players set {p.a.name} coins 7")
    for held, text in (
            ("stone 5", "{type:set_count,count:{type:score,target:this,score:coins}}"), ("stone 5", "{type:limit_count,limit:3}"), ("stone 5", "{type:limit_count,limit:{min:9}}"),
            ("stone 5", "{type:copy_name,source:this}"), ("stone 5", "{type:set_name,entity:this,name:{selector:\"@s\"}}"),
            ("stone 5", "{type:set_lore,entity:this,mode:append,lore:[{score:{name:\"@s\",objective:coins}}]}"),
            ("player_head", "{type:fill_player_head,entity:this}"), ("stone", "{type:fill_player_head,entity:this}"),
            ("diamond_sword", "{type:set_attributes,modifiers:[{id:\"a:b\",attribute:attack_damage,amount:3,operation:add_value,slot:mainhand}]}"),
            ("diamond_sword", "{type:set_attributes,replace:false,modifiers:[{id:\"a:b\",attribute:luck,amount:3,operation:add_value,slot:[head]}]}"),
            ("white_banner", "{type:set_banner_pattern,append:true,patterns:[{pattern:cross,color:red}]}"),
            ("firework_rocket", "{type:set_fireworks,flight_duration:3,explosions:{mode:append,values:[{shape:star,colors:[I;255],has_trail:true}]}}"),
            ("firework_star", "{type:set_firework_explosion,shape:burst,colors:[I;1,2],twinkle:true}"),
            ("written_book", "{type:set_book_cover,title:T,author:A,generation:1}"), ("written_book", "{type:set_written_book_pages,mode:append,pages:[\"one\",{text:two}]}"),
            ("writable_book", "{type:set_writable_book_pages,mode:replace_all,pages:[one,two]}"), ("stone", "{type:set_custom_model_data,floats:{mode:append,values:[1.5]}}"),
            ("stone[custom_data={a:{b:2}}]", "{type:copy_custom_data,source:this,ops:[{source:\"Health\",target:\"h\",op:replace}]}"),
            ("shulker_box", "{type:set_contents,component:container,entries:[{type:item,name:apple},{type:item,name:dirt}]}"),
            ("chest", "{type:set_loot_table,loot_table_id:\"minecraft:chests/simple_dungeon\",seed:7L}"), ("stone 5", "{type:explosion_decay}"),
            ("stone 5", "{type:enchanted_count_increase,enchantment:looting,count:1}"), ("stone 5", "{type:apply_bonus,enchantment:fortune,formula:ore_drops}"),
            ("stone 5", "{type:copy_state,block:stone,properties:[]}"), ("stone 5", "{type:copy_components,source:this,include:[custom_name]}"), ("stone 5", "{type:nonsense}"),
            ("stone 5", "[{type:set_count,count:0},{type:set_name,name:x},{type:set_count,count:1}]"),
            ("stone[lore=[a]]", "[{type:set_count,count:0},{type:set_lore,mode:append,lore:[b]},{type:set_count,count:1}]"),
            ("diamond_sword[damage=3]", "[{type:set_count,count:0},{type:set_damage,damage:0.5},{type:set_components,components:{unbreakable:{}}},{type:set_count,count:1}]"),
            ("stone 5", "{type:set_instrument,options:\"minecraft:ponder_goat_horn\"}"), ("stone 5", "{type:set_stew_effect,effects:[]}"), ("stone 5", "[]"), ("stone 5", "\"my:pack\"")):
        name, _, n = held.partition(" ")
        p.said(p.a, f"item replace entity @s weapon with {name} {n or 1}")
        out.append((f"{held}: {text}", {"said": words(p.said(p.a, f"item modify entity @s weapon {text}")), "is": words(p.said(p.a, "data get entity @s SelectedItem"))}))
    p.said(p.a, SLOTS)
    return out


def numbers(p) -> list:
    out: list = []
    for text in ("7", "-3", "2.9", "+7", "+2.9", "7b", "[7]", "{type:abs,input:-4}", "{type:abs,input:-2147483648}", "{type:negate,input:4}", "{type:negate,input:-2147483648}", "{type:add,inputs:[1,2,3]}",
                 "{type:add,inputs:[2147483647,1]}", "{type:mul,inputs:[2,3,4]}", "{type:mul,inputs:[]}", "{type:avg,inputs:[1,2,4]}", "{type:avg,inputs:[]}", "{type:max,inputs:[1,9]}",
                 "{type:max,inputs:[]}", "{type:min,inputs:[]}", "{type:sub,left:1,right:9}", "{type:sub,left:-2147483648,right:1}", "{type:div,left:-7,right:2}",
                 "{type:div,left:-2147483648,right:-1}", "{type:floor_div,left:-7,right:2}", "{type:floor_div,left:-2147483648,right:-1}", "{type:mod,left:-7,right:2}",
                 "{type:floor_mod,left:-7,right:2}", "{type:div,left:1,right:0}", "{type:pow,base:-3,exponent:3}", "{type:pow,base:0,exponent:0}", "{type:pow,base:2,exponent:-1}",
                 "{type:pow,base:10,exponent:10}", "{type:from_float,input:3.9}", "{type:from_float,input:-3.9}", "{type:from_float,input:1e20}",
                 "{type:from_float,input:{type:div,left:0,right:0}}", "{type:uniform,min:5,max:5}", "{type:uniform,min:5,max:2}", "{type:binomial,n:4,p:1.0}", "{type:binomial,n:4,p:0.0}",
                 "{type:score,target:{type:fixed,name:nobody},score:nonsense}", "{type:score,target:{type:fixed,name:nobody},score:nonsense,fallback:5}",
                 "{type:storage,storage:\"a:b\",path:c}", "{type:storage,storage:\"a:b\",path:c,fallback:5}", "{type:storage,storage:\"a:b\",path:\"a..b\"}",
                 "{type:conditional,condition:{type:killed_by_player},on_true:1}", "{type:number_dispatcher,cases:[]}", "{type:number_dispatcher,cases:[],default:4}",
                 "{type:weighted_list,distribution:[{data:3,weight:1}]}", "{type:weighted_list,distribution:[]}", "{type:nonsense}", "{}", "nonsense", "minecraft:brewing/uses_default", "\"minecraft:brewing/uses_default\""):
        played(p, out, (f"compute default integer {text}",))
    for text in ("{type:ceil,input:3000000000.0f}", "{type:floor,input:3000000000.0f}", "{type:round,input:3000000000.0f}", "2.5", "2", "-2.5", "2.5 10", "0.1 3", "+2.5", "+2", "+2.5 10", "+0.1 3", "{type:sqrt,input:2}", "{type:sqrt,input:-1}", "{type:length,inputs:[3,4]}", "{type:round,input:-2.5}", "{type:round,input:2.5}",
                 "{type:truncate,input:-2.7}", "{type:floor,input:-2.2}", "{type:ceil,input:2.2}", "{type:cos,input:1}", "{type:sin,input:1}", "{type:div,left:1,right:0}",
                 "{type:mod,left:5.5,right:2}", "{type:mod,left:1,right:0}", "{type:pow,base:2,exponent:0.5}", "{type:pow,base:0,exponent:0}", "{type:from_int,input:7}",
                 "{type:avg,inputs:[]}", "{type:max,inputs:[]}", "{type:mul,inputs:[1e30,1e30]}", "1e20", "nonsense", "minecraft:cooking/fast_speed_multiplier"):
        played(p, out, (f"compute default float {text}",))
    played(p, out, ("compute", "compute default", "compute block ~ ~ ~", "compute block 30000000 0 0 integer 1", "compute entity @e[tag=nobody,limit=1] integer 1", "compute entity @a integer 1"))
    return out


def seeds(p) -> list:
    """What a mob leaves by a seed of its own (DeathLootTableSeed): the same in every world, whatever was drawn before."""
    out: list = []
    for kind, tag in (("witch", ""), ("zombie", ""), ("evoker", ""), ("elder_guardian", ""), ("pig", ",DeathLootTable:\"minecraft:chests/simple_dungeon\""),
                      ("cow", ",DeathLootTable:\"minecraft:chests/shipwreck_supply\"")):
        for seed in (5, 6, 77):
            p.console("kill @e[type=item]")
            p.run(1)
            p.console(f"summon {kind} {p.w(6, 0, 3)} {{NoAI:1b,Tags:[seeded],DeathLootTableSeed:{seed}L{tag}}}")
            p.console("kill @e[tag=seeded]")
            left: list = []
            for _ in range(40):         # each of them, one after the other: which is first is no server's to say
                said = p.said(p.a, "data get entity @e[type=item,limit=1] Item")
                if not said or said[0].get("translate") != "commands.data.entity.query":
                    break
                left.append(str(said[0]["with"][-1]))
                p.said(p.a, "kill @e[type=item,limit=1]")
            out.append((f"{kind} {seed}", {"left": sorted(left)}))
            p.run(22)
    p.console("kill @e[type=item]")
    return out


def items(p) -> list:
    """Item predicates: how many of what one carries /clear counts by each."""
    out: list = []
    p.said(p.a, SLOTS)
    for slot, held in enumerate(("diamond_sword[damage=3]", "diamond_sword[enchantments={sharpness:2,unbreaking:1}]", "stone 5", "stone", "stone[custom_data={a:1,b:{c:2}}]",
                                 "enchanted_book[stored_enchantments={mending:1}]", "potion[potion_contents={potion:swiftness}]",
                                 "bundle[bundle_contents=[{id:apple,count:2}]]", "leather_chestplate[trim={material:gold,pattern:coast}]")):
        name, _, n = held.partition(" ")
        p.said(p.a, f"item replace entity @s hotbar.{slot} with {name} {n or 1}")
    for what in ("*", "stone", "#swords", "minecraft:stone", "*[]", "*[damage=3]", "*[damage=4]", "*[damage]", "*[!damage]", "*[!damage,!custom_data]", "*[count=5]", "*[count~{min:2}]",
                 "*[count]", "*[!count=1]", "*[damage~{damage:{min:1}}]", "*[damage~{durability:{max:1558}}]", "*[enchantments~[{enchantments:sharpness}]]",
                 "*[enchantments~[{enchantments:sharpness,levels:{min:3}}]]", "*[enchantments~[{levels:1}]]", "*[enchantments={sharpness:2,unbreaking:1}]", "*[enchantments={sharpness:2}]",
                 "*[stored_enchantments~[{enchantments:[mending]}]]", "*[potion_contents~swiftness]", "*[potion_contents~[\"minecraft:healing\"]]", "*[custom_data~{a:1}]",
                 "*[custom_data~{b:{}}]", "*[custom_data={a:1}]", "*[custom_data~\"{a:1}\"]", "*[bundle_contents~{items:{contains:[{items:apple}]}}]", "*[bundle_contents~{items:{size:1}}]",
                 "*[bundle_contents~{items:{count:[{test:{items:apple},count:1}]}}]", "*[trim~{material:gold}]", "*[trim~{pattern:wild}]", "*[max_damage~{}]", "*[max_damage]",
                 "*[damage=3|count=5]", "*[damage=3|count=5,custom_data|damage]", "*[ damage = 3 , count ]", "* [damage=3]",
                 "nonsense", "#nonsense", "*[nonsense]", "*[nonsense=1]", "*[nonsense~1]", "*[damage", "*[damage=3", "*[damage=3,", "*[damage=3|", "*[damage=]", "*[damage=-1]", "*[damage~3]",
                 "*[count~x]", "*[!]", "*[!!damage]", "*[creative_slot_lock]", "*x"):
        played(p, out, (f"clear @s {what} 0",))
    p.said(p.a, SLOTS)
    return out


def record(p) -> dict:
    out: dict = {}
    for part, play in (("loot_seeds", seeds), ("loot_command", command), ("loot_tables", tables), ("loot_conditions", conditions), ("loot_modifiers", modifiers), ("loot_numbers", numbers),
                       ("loot_items", items)):
        if not p.only or part in p.only:
            out[part] = play(p)
            p.clean()
    return out
