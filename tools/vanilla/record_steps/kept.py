# SPDX-License-Identifier: GPL-3.0-or-later
"""What is left of a stack that a tag has when something in it is wrong (src/item/codec.hpp, `partial`; docs/conventions/item-stacks.md): the tag of an entity
is read as a world's is, whoever writes it - `/summon` here -, and vanilla goes on with what its codecs could read of it (TagValueInput.read:
"error.partialValue()"). Each row is a stack's components as they are said; what is compared is what the stack then has. The same in `/give` is
an error as a whole, and is asked of a few."""
import re

PARTS = {"kept_stacks", "kept_said"}

ROWS = (
    # ---- texts
    'lore=["one",5,{text:"two",color:"nocolour",bold:1b},{text:"three",extra:[5,"four"]},{},["five",5],[5],{translate:"six",with:["a",{},"b"]},'
    '{type:"translatable",translate:"seven",with:["a",{},"b"]},{type:"translatable",translate:"eight",with:5,fallback:5}]',
    'lore=5', 'lore=[5]', 'lore=[{text:"a",extra:[5]},{text:"b",extra:[]},{text:"c",extra:5}]',
    'lore=[{type:"nope",text:"a"},{type:"text",translate:"a"},{keybind:"key.jump",italic:"x"},{score:{name:"a"}},{type:"selector",selector:"@s",separator:5},'
    '{selector:"@s",separator:5},{type:"nbt",nbt:"a",storage:"b:c",separator:{},interpret:"x"},{nbt:"a",storage:"b:c",separator:["x",5]}]',
    'custom_name={text:"a",click_event:{action:"nope"},hover_event:{action:"show_item",id:"stone",count:100,components:{damage:-1,rarity:"epic"}},font:"no font!",'
    'insertion:5,shadow_color:"x",underlined:1b}',
    'custom_name={text:"a",hover_event:{action:"show_entity",id:"pig",uuid:[I;1,2,3,4],name:5}}',
    'custom_name={text:"a",hover_event:{action:"show_entity",id:"nope",uuid:[I;1,2,3,4]},click_event:{action:"change_page",page:0}}',
    'custom_name={text:"a",hover_event:{action:"show_text",value:["b",5]}}', 'custom_name={text:"a",hover_event:{action:"show_text",value:5}}',
    'custom_name={type:"object",object:"atlas",atlas:5,sprite:"a",fallback:5}', 'custom_name={object:"atlas",atlas:5,sprite:"a"}', 'custom_name={sprite:"a",atlas:5}',
    'custom_name={type:"object",object:"player",player:{name:"a",texture:5},hat:"x"}', 'custom_name=5', 'item_name=["a",[]]',
    'writable_book_content={pages:["a",5,{raw:"b",filtered:5},{raw:5}]}', 'writable_book_content={pages:5}', 'writable_book_content=5',
    'written_book_content={title:"t",author:"a",generation:9,pages:["x",5,{raw:"y",filtered:5},{raw:5}],resolved:"x"}',
    'written_book_content={title:{raw:"t",filtered:5},author:"a"}', 'written_book_content={title:5,author:"a"}', 'written_book_content={title:"t"}',
    'sign_text_front={messages:["a","b","c","d","e"],color:"nope",has_glowing_text:"x"}', 'sign_text_front={messages:["a","b","c",5]}',
    'sign_text_front={messages:["a","b","c","d"],filtered_messages:["e","f","g",5]}', 'sign_text_front={messages:["a","b",5,"c","d"]}',
    'custom_name={text:"a",color:"nocolour",shadow_color:[1.0f,0.5f,0.0f,0.5f]}', 'custom_name={text:"a",shadow_color:[1.0f,0.5f],bold:1b}',
    'lore=[5,"x",{text:"a",shadow_color:[1.0f,1.0f,1.0f,1.0f,1.0f]}]', 'custom_name={text:"a",click_event:{action:"open_url",url:"ftp://a"},bold:1b}',
    'custom_name={text:"a",hover_event:{action:"show_entity",id:"pig",uuid:"no uuid"},bold:1b}',
    # ---- effects
    'potion_contents={custom_effects:[{id:speed,duration:200},{id:nope},{id:haste,amplifier:1,hidden_effect:5},5,{id:luck,duration:"x",ambient:"x",show_icon:0b}]}',
    'potion_contents={potion:nope,custom_color:"x",custom_effects:5,custom_name:5}', 'potion_contents={potion:swiftness,custom_effects:[5]}', 'potion_contents=nope',
    'suspicious_stew_effects=[{id:speed},{id:nope},{id:haste,duration:"x"}]', 'suspicious_stew_effects=5',
    'consumable={consume_seconds:-1,animation:nope,sound:nope,has_consume_particles:"x",on_consume_effects:[{type:nope},{type:apply_effects,effects:[{id:speed},'
    '{id:nope}],probability:2},{type:apply_effects},{type:teleport_randomly,diameter:-1},{type:remove_effects,effects:[speed,nope]},'
    '{type:remove_effects,effects:nope},{type:play_sound,sound:nope}]}',
    'consumable={consume_seconds:2,on_consume_effects:5}', 'consumable=5', 'death_protection={death_effects:5}', 'death_protection={death_effects:[{type:clear_all_effects},5]}',
    'food={nutrition:1,saturation:1,can_always_eat:"x"}', 'food={nutrition:-1,saturation:1}', 'food={nutrition:1}',
    # ---- what is worn and fought with
    'attribute_modifiers=[{type:armor,id:a,amount:1,operation:add_value},{type:nope,id:b,amount:1,operation:add_value},{type:armor,id:c,amount:2,operation:add_value,'
    'slot:nope,display:{type:override}},{type:armor,id:d,amount:3,operation:add_value,slot:head,display:{type:override,value:["x",5]}},{type:armor,id:e,amount:4,'
    'operation:add_value,display:5},{type:armor,id:f,amount:"x",operation:add_value}]',
    'equippable={slot:head,equip_sound:nope,asset_id:5,camera_overlay:"No!",allowed_entities:[pig,nope],swappable:"x",damage_on_hurt:0b}', 'equippable={slot:nope}',
    'equippable={slot:head,allowed_entities:"#nope"}', 'equippable={slot:head,allowed_entities:[nope]}',
    'tool={rules:[{blocks:stone,speed:-1},{blocks:nope,speed:2},{blocks:[stone,nope],correct_for_drops:"x"},{speed:1}],default_mining_speed:"x",damage_per_block:-1,'
    'can_destroy_blocks_in_creative:0b}', 'tool={rules:5}', 'tool={}',
    'weapon={item_damage_per_attack:-1,disable_blocking_for_seconds:-1}', 'weapon={item_damage_per_attack:3,disable_blocking_for_seconds:"x"}',
    'use_cooldown={seconds:1,cooldown_group:"No!"}', 'use_cooldown={seconds:0}', 'use_effects={can_sprint:1b,speed_multiplier:5,interact_vibrations:"x"}',
    'attack_range={min_reach:-1,max_reach:70,hitbox_margin:0.5,mob_factor:3}',
    'kinetic_weapon={delay_ticks:-1,contact_cooldown_ticks:5,damage_conditions:{max_duration_ticks:5,min_speed:"x"},knockback_conditions:{max_duration_ticks:-1}}',
    'piercing_weapon={deals_knockback:"x",sound:nope,dismounts:1b}', 'attack_animation={type:nope,duration:-1}', 'attack_animation={type:stab,duration:-1}',
    'blocks_attacks={block_delay_seconds:-1,damage_reductions:[{base:1,factor:0.5,horizontal_blocking_angle:-5},{base:1}],item_damage:{threshold:1},bypassed_by:nope}',
    'blocks_attacks={damage_reductions:5,block_delay_seconds:1,item_damage:5,block_sound:5}', 'blocks_attacks={damage_reductions:[5],bypassed_by:[cactus,nope]}',
    'repairable={items:[stone,nope]}', 'repairable={items:nope}', 'damage_resistant={types:"#nope"}', 'damage_resistant={types:[cactus,nope]}',
    'mob_visibility={targeting_entity_types:[pig,nope],visibility:0.5}', 'mob_visibility={targeting_entity_types:pig,visibility:11}',
    'enchantments={sharpness:3,nope:1,smite:300,looting:"x"}', 'enchantments=5', 'trim={material:iron,pattern:nope}',
    # ---- what is shown
    'fireworks={flight_duration:"x",explosions:[{shape:star,colors:[1,"x",2],has_trail:"x",has_twinkle:1b},{shape:nope}]}', 'fireworks={flight_duration:2,explosions:5}',
    'firework_explosion={shape:star,colors:5,fade_colors:[1]}', 'firework_explosion={shape:nope}',
    'banner_patterns=[{pattern:globe,color:red},{pattern:nope,color:red},{pattern:creeper,color:nope}]', 'block_state={facing:"north",half:5}', 'block_state=5',
    'custom_model_data={floats:[1,"x"],flags:5,strings:["a",5],colors:[1,[0.5,0.5,0.5],"x",[1.0,1.0],[0.25,0.5,0.75,1.0]]}', 'dyed_color=[0.5,0.5,0.5,0.5]', 'dyed_color=[0.5,0.5]',
    'tooltip_display={hide_tooltip:"x",split_lines:0b,hidden_components:[damage,nope,lore]}', 'tooltip_display={hidden_components:5}',
    'map_decorations={a:{type:red_x,x:1,z:2,rotation:3},b:{type:nope,x:1,z:2,rotation:3},c:5}', 'debug_stick_state={oak_stairs:facing,stone:facing,nope:a,dirt:5}',
    'profile={name:"a b"}', 'profile={id:[I;1,2,3,4],name:"n",properties:[{name:"a",value:"b"},{name:5,value:"c"},{name:"d",value:"e",signature:5}]}',
    'profile={id:[I;1,2,3,4],name:"n",properties:5}', 'profile={id:[I;1,2,3,4],name:"n",properties:{a:["b",5],c:5}}', 'profile={name:"n",properties:5}', 'profile={id:[I;1,2,3],name:"n"}', 'profile={id:[1,2,3,4,5],name:"n",properties:[{name:"a",value:"b"}]}',
   
    'profile={name:"n",texture:"No!",cape:"a",model:nope}', 'profile="a b"',
    # ---- what holds something
    'container=[{slot:0,item:{id:stone}},{slot:300,item:{id:stone}},{slot:2,item:{id:stone,count:100,components:{damage:-1,rarity:"epic",nope:1}}},{slot:3,item:{id:nope}},{slot:4,item:{id:dirt,components:5}}]',
    'bundle_contents=[{id:stone},{id:nope},{id:dirt,count:"x"},5]', 'charged_projectiles=[{id:arrow},{id:nope}]', 'pot_decorations={back:{id:nope},left:{id:brick}}',
    'use_remainder={id:stone,count:0}', 'use_remainder={id:nope}', 'sulfur_cube_content={id:stone,count:"x"}',
    'bees=[{entity_data:{id:bee},ticks_in_hive:1,min_ticks_in_hive:2},{entity_data:{},ticks_in_hive:1,min_ticks_in_hive:2},{entity_data:{id:bee},ticks_in_hive:"x",min_ticks_in_hive:2}]',
    'recipes=["a",5,"No!"]', 'recipes=5', 'container_loot={loot_table:"a",seed:"x"}', 'container_loot={seed:1}',
    'lodestone_tracker={target:{dimension:overworld,pos:[1,2]},tracked:0b}', 'lodestone_tracker={target:{dimension:overworld,pos:[1,2,3,4]},tracked:"x"}',
    'can_break=[{blocks:stone,state:{a:"b",c:5,d:{min:5,max:"1"}}},{blocks:nope},5]', 'can_break=[5]', 'can_break={blocks:nope,state:5,components:{damage:-1,rarity:"epic"}}',
    'lock={items:nope,count:{min:5,max:1}}', 'lock={items:[stone,nope],count:{min:"x",max:3},components:{damage:-1,rarity:"epic"}}', 'lock={components:5,count:"x"}',
    'dispense_behavior=[{type:spawn_tnt},{type:nope},{type:shoot_projectile,offset:[1,2,3,4],scale:1,uncertainty:1,power:1,sound:5},{type:shoot_projectile,offset:[1,2],scale:1,'
    'uncertainty:1,power:1},{type:shoot_projectile,offset:[1,2,3],scale:1,uncertainty:200,power:1}]', 'dispense_behavior=5',
    'compostable={layers:5b}', 'compostable={layers:{}}', 'cooking_fuel={burn_time:5}', 'provides_banner_patterns=[globe,nope]', 'provides_banner_patterns="#nope"',
    # ---- a value that is none, beside one that is one
    'damage=-1', 'max_stack_size=100', 'rarity=nope', 'item_model="No!"', 'nope=1',
)


def flat(v) -> str:
    """The words of an answer, a tag printed among them, without its colours."""
    if isinstance(v, list):
        return "".join(map(flat, v))
    if isinstance(v, dict):
        return v.get("text", "") + flat(v.get("extra", [])) + ("" if "translate" not in v else v["translate"] + " " + flat(v.get("with", [])[1:]))
    return str(v)


def record(p) -> dict:
    out = {part: p.steps(part) for part in PARTS if not p.only or part in p.only}
    if "kept_stacks" in out:
        for row in ROWS:
            name, value = row.split("=", 1)
            p.console(f'summon item {p.w(3, 0, 3)} {{NoGravity:1b,PickupDelay:32767s,Tags:["kept"],Item:{{id:"minecraft:stone",count:1,'
                      f'components:{{"minecraft:{name}":{value},"minecraft:repair_cost":7}}}}}}')
            # (One at a time: two components whose names share a place in a tag's map stand in it in the order of vanilla's memory.)
            out["kept_stacks"].append((row, {what: flat(p.said(p.a, f'data get entity @e[tag=kept,limit=1] Item.components."minecraft:{of}"'))
                                             for what, of in (("has", name), ("beside", "repair_cost"))}))
            p.console("kill @e[tag=kept]")
            p.run(1)
        many = ",".join(f'"t{i}"' for i in range(1025))
        for name, tag in (("a name in part", 'CustomName:{text:"a",color:"nocolour",extra:[5,"b"]}'), ("a name that is none", "CustomName:[5]"),
                          ("words, and what is none", 'Tags:["kept","a",5,"b",{}]'), ("words, too many", f'Tags:["kept",{many}]')):
            p.console(f'summon pig {p.w(3, 0, 3)} {{NoAI:1b,Silent:1b,{tag}}}')
            has = flat(p.said(p.a, "data get entity @e[type=pig,limit=1] CustomName"))
            words = sorted(re.findall('"([^"]*)"', flat(p.said(p.a, "data get entity @e[type=pig,limit=1] Tags"))))    # (a set: in no order)
            out["kept_stacks"].append((name, {"named": has, "words": [len(words), *words[:5]]}))
            p.console("kill @e[type=pig]")
            p.run(25)
    if "kept_said" in out:
        p.console(f"clear {p.a.name}")
        for row in ('lore=["one",5]', 'potion_contents={custom_effects:[{id:speed},{id:nope}]}', 'food={nutrition:1,saturation:1,can_always_eat:"x"}', 'enchantments={sharpness:3,nope:1}',
                    'sign_text_front={messages:["a","b","c","d"],filtered_messages:["e","f","g",5]}', 'suspicious_stew_effects=[{id:haste,duration:"x"}]'):
            out["kept_said"].append((row, {"given": [m.get("translate") for m in p.said(p.a, f"give @s stone[{row}]") if isinstance(m, dict)],
                                           "has": flat(p.said(p.a, "data get entity @s Inventory[0].components"))}))
            p.console(f"clear {p.a.name}")
    return out
