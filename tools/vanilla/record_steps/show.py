# SPDX-License-Identifier: GPL-3.0-or-later
"""What a command puts on a client's screen (docs/conventions/commands.md, "What a command shows"): /title, /particle, /posteffect,
/dialog - every way of writing each, with its errors, and what the clients are sent; a post effect over a death, another dimension and
a visit; dialogs of every type, as vanilla writes what was typed."""
import mcproto as mc

PARTS = {"show_title", "show_particle", "show_posteffect", "show_dialog", "show_dialog_codec"}
# What stands in these in vanilla are DataFixerUpper's words, which this server does not repeat.
WHY = {"particle.invalidOptions", "argument.resource_or_id.failed_to_parse", "argument.component.invalid"}


def without_why(v):
    if isinstance(v, dict):
        if v.get("translate") in WHY:
            return v | {"with": ["<why>"]}
        return {k: without_why(x) for k, x in v.items()}
    return [without_why(x) for x in v] if isinstance(v, list) else v


def as_sent(v):
    """A tag in the order its entries came in."""
    return v if isinstance(v, (str, type(None))) else mc.snbt(v)


def record(p) -> dict:
    out = {part: p.steps(part) for part in PARTS if not p.only or part in p.only}
    a, b = p.a, p.b

    def played(part: str, log, *lines: str, client=None) -> None:
        """Each line, what its player is answered, and what both clients have by then more of: log(c) is a list."""
        steps = out[part]
        for line in lines:
            marks = [len(log(c)) for c in (a, b)]
            said = without_why(p.said(client or a, line))
            p.run(1)
            name, names = line.replace(a.name, "<A>").replace(b.name, "<B>"), {n for n, _ in steps}
            while name in names:
                name += " (again)"
            steps.append((name, {"said": said, "A": log(a)[marks[0]:], "B": log(b)[marks[1]:]}))

    if "show_title" in out:
        for line in ("add shown dummy", "add other dummy"):
            p.console("scoreboard objectives " + line)
        p.console(f"scoreboard players set {a.name} shown 5")
        p.console(f"scoreboard players set {b.name} shown 7")
        log = lambda c: [[name, said] for name, said in c.title_log]        # noqa: E731
        t = f"title {b.name} "
        played("show_title", log, t + 'title "Hi"', t + 'subtitle {text:"Hi",color:"red",bold:true}', t + "actionbar [a,b]", t + "times 1 2 3", t + "times 1s 2d 0.5s",
               t + "clear", t + "reset", 'title @a title "All"', 'title @a subtitle "All"', 'title @a actionbar "All"', "title @a times 0 0 0", "title @a clear", "title @a reset",
               'title @a title {score:{name:"*",objective:"shown"},color:"red"}', 'title @a actionbar {score:{name:"*",objective:"other"}}',
               f'title @a subtitle ["",{{score:{{name:"{b.name}",objective:"shown"}}}}]', 'title @s title {score:{name:"@a",objective:"shown"}}',
               'title @s title {score:{name:"@e[tag=nobody]",objective:"shown"}}', "title @s title {translate:\"block.minecraft.stone\",with:[1,\"a\"]}",
               'title Nobody_there title "x"', "title @a[name=x] clear", "title @e clear", 'title @s title {text:3}', "title @s title {", "title @s title", "title @s",
               "title", t + "times 1 2", t + "times -1 2 3", t + "times 1 2 -3", t + "times a 2 3", t + "times 1x 2 3", t + "nothing", t + "clear now")
        played("show_title", log, t + 'title "x"', client=b)

    if "show_particle" in out:
        # (Whoever looks for one: both stand two blocks west of the place.)
        x, y, z = p.at(0, 1, 0)

        def log(c):
            return [[kind, options, [[round(v - o, 6) for v, o in zip(at, (x, y, z))], spread, speed, count], *shown]
                    for (kind, options, *shown), (_, at, spread, speed, count) in zip(c.particle_options, c.particles)]
        at = f"{x} {y} {z}"
        q = lambda what, more="0 0 0 0 1": f"particle {what} {at} {more}"       # noqa: E731
        played("show_particle", log, "particle flame", f"particle minecraft:flame {at}", q("flame"), q("flame", "1 2 3 0.5 10"), q("flame", "1.25 0 -3 0 0"),
               q("flame", "~ ~ ~ 0 1"), q("flame", "0 0 0 0 1 normal"), q("flame", "0 0 0 0 1 force"), q("flame", "0 0 0 0 1 force @a"), q("flame", f"0 0 0 0 1 normal {b.name}"),
               f"particle flame {x}.5 {y} {z}.5 0 0 0 0 1", f"particle flame {x + 60} {y} {z} 0 0 0 0 1", f"particle flame {x + 60} {y} {z} 0 0 0 0 1 force",
               f"particle flame {x + 1000} {y} {z} 0 0 0 0 1 force", f"execute in minecraft:the_nether run particle flame {at} 0 0 0 0 1 force",
               f"execute in minecraft:the_nether run particle flame {at} 0 0 0 0 1 force @a")
        played("show_particle", log, *(q(what) for what in (
            "block{block_state:stone}", 'block{block_state:"minecraft:oak_stairs"}', 'block_marker{block_state:{id:"minecraft:oak_stairs",properties:{facing:"west"}}}',
            "falling_dust{block_state:sand}", "dust_pillar{block_state:sand}", "block_crumble{block_state:sand}", "dust{color:[1.0,0.5,0.25],scale:1.5}", "dust{color:255,scale:4}",
            "dust_color_transition{from_color:[1,0,0],to_color:255,scale:1}", "effect", "effect{color:255}", "instant_effect{color:[0.1,0.2,0.3],power:2}", "entity_effect{color:-1}",
            "entity_effect{color:[0.1,0.2,0.3,0.4]}", "tinted_leaves{color:255}", "flash{color:255}", "dragon_breath", "dragon_breath{power:0.5}", "item{item:stone}",
            'item{item:{id:"minecraft:diamond_sword",count:1,components:{"minecraft:damage":3}}}', "sculk_charge{roll:0.5}", "shriek{delay:7}",
            f"vibration{{destination:{{type:block,pos:[{x},{y},{z}]}},arrival_in_ticks:20}}", "trail{target:[1.5,2,3],color:[0,1,0],duration:20}",
            "geyser{water_blocks:3}", "geyser_plume{water_blocks:3}", "geyser_base{water_blocks:3,burst_impulse_base:0.5}", "geyser_poof{water_blocks:3,burst_impulse_base:0.5}",
            "flame{more:1}")))
        played("show_particle", log, *(q(what) for what in (
            "nothing", "Flame", "a:flame", "block", "block{block_state:nothing}", "dust", "dust{color:[1,0,0]}", "dust{color:[1,0],scale:1}", "dust{color:1,scale:0.001}",
            "dust{color:1,scale:5}", "dust{", "entity_effect", "entity_effect{color:[1,1,1]}", "effect{power:x}", "item{item:air}", "item{item:{id:stone,count:100}}", "sculk_charge",
            "shriek", "vibration{destination:{type:block,pos:[1,2]},arrival_in_ticks:1}", "vibration{destination:{type:entity,source_entity:[I;1,2,3,4]},arrival_in_ticks:1}",
            "trail{target:[1,2,3],color:1,duration:0}", "geyser{water_blocks:0}", "geyser_base{water_blocks:1}")))
        played("show_particle", log, "particle", "particle flame 1 2", q("flame", ""), q("flame", "1 1 1"), q("flame", "1 1 1 0"), q("flame", "1 1 1 -1 1"), q("flame", "1 1 1 0 -1"),
               q("flame", "1 1 1 0 1 never"), q("flame", "0 0 0 0 1 force Nobody_there"), q("flame", "0 0 0 0 1 force @e"), q("flame", "^ ^ ^1 0 1"))
        played("show_particle", log, "particle flame", client=b)

    if "show_posteffect" in out:
        log = lambda c: c.post_effect_log       # noqa: E731
        steps = out["show_posteffect"]
        steps.append(("as they joined", {"A": log(a)[:1], "B": log(b)[:1]}))
        e = "posteffect "
        played("show_posteffect", log, e + f"list {b.name}", e + f"clear {b.name}", e + f"remove {b.name} creeper", e + f"add {b.name} creeper", e + f"add {b.name} creeper",
               e + "add @a minecraft:creeper", e + "add @a a:b/c", e + f"list {b.name}", e + "list @s", e + "list @a", e + f"remove {b.name} minecraft:creeper", e + "remove @a a:b/c",
               e + "remove @a a:b/c", e + f"list {b.name}", e + "add @a invert", e + "clear @a", e + "clear @a", e + "add Nobody_there creeper", e + "list Nobody_there",
               e + "add @a Bad", e + "add @a", e + "add", e, "posteffect", e + "clear", e + "nothing @a", e + "list")
        played("show_posteffect", log, e + "list @s", client=b)
        # Over a death, another dimension and back, and a visit.
        third = p.third("C")
        p.console(f"posteffect add {third.name} creeper")
        p.console(f"posteffect add {third.name} a:b")
        p.run(1)
        steps.append(("told in one tick", {"C": third.post_effect_log}))
        steps.append(("its tag", {"said": p.said(a, f"data get entity {third.name} post_effects")}))
        mark = len(third.post_effect_log)
        p.console(f"kill {third.name}")
        p.run(2)
        third.send("client_command", mc.varint(0))
        p.run(3)
        steps.append(("back from death", {"C": third.post_effect_log[mark:]}))
        p.gone(third)
        third = p.third("C")
        steps.append(("back on the server", {"C": third.post_effect_log}))
        p.gone(third)

    if "show_dialog" in out:
        log = lambda c: [as_sent(v) for v in c.dialog_log]      # noqa: E731
        d = f"dialog show {b.name} "
        played("show_dialog", log, d + "server_links", d + "minecraft:custom_options", d + "quick_actions", "dialog show @a server_links", d + '{type:notice,title:"Hi"}',
               f"dialog clear {b.name}", "dialog clear @a", d + "nothing", d + "a:b", d + "Bad", d + "{", d + "{}", d + "3", d + '"server_links"', d + "[]", "dialog show Nobody_there server_links",
               "dialog clear Nobody_there", f"dialog show {b.name}", "dialog show", "dialog clear", "dialog", "dialog show @e server_links")
        played("show_dialog", log, d + "server_links", client=b)
        for text in ('{text:"x",click_event:{action:"show_dialog",dialog:"server_links"}}', '{text:"x",click_event:{action:"show_dialog",dialog:{type:"notice",title:"Hi",pause:1b}}}',
                     '{text:"x",click_event:{action:"custom",id:"a"}}', '{text:"x",click_event:{action:"custom",id:"a:b",payload:{z:1b,a:[1,2]}}}',
                     '{text:"x",click_event:{action:"show_dialog",dialog:"nothing"}}', '{text:"x",click_event:{action:"custom"}}'):
            out["show_dialog"].append((text, {"said": [without_why(m) if isinstance(m, str) else mc.snbt(m) if "click_event" in m else without_why(m)
                                                       for m in p.said(a, "tellraw @s " + text)]}))
        # What a click tells the server comes to nothing: whoever says it is still there.
        a.send("custom_click_action", mc.custom_click("a:b", {"a": 1}))
        a.send("custom_click_action", mc.custom_click("a:b"))
        out["show_dialog"].append(("custom_click_action", {"said": p.said(a, "dialog clear @s"), "put out": a.put_out}))

    if "show_dialog_codec" in out:
        log = lambda c: [as_sent(v) for v in c.dialog_log]      # noqa: E731

        def dialogs(form: str, *each: str) -> None:
            played("show_dialog_codec", log, *("dialog show @s " + form.replace("%", one) for one in each))
        dialogs("%", '{type:notice,title:"T"}', '{type:"minecraft:notice",title:{text:"T"},external_title:"E",can_close_with_escape:0b,pause:0b,after_action:none,body:[],inputs:[]}',
                "{type:notice,title:T,after_action:wait_for_response}", "{type:notice,title:T,after_action:none}", "{type:notice,title:T,after_action:other}", "{type:notice}", "{title:T}",
                "{type:other,title:T}", "{type:notice,title:3}", "{type:notice,title:T,pause:x}", "{type:notice,title:T,more:1}",
                "{type:confirmation,title:T,yes:{label:Y},no:{label:N}}", "{type:confirmation,title:T,yes:{label:Y}}",
                "{type:multi_action,title:T,actions:[{label:A},{label:B}],exit_action:{label:X},columns:3}", "{type:multi_action,title:T,actions:[]}", "{type:multi_action,title:T,actions:[{label:A}],columns:0}",
                "{type:server_links,title:T}", "{type:server_links,title:T,exit_action:{label:X},columns:1,button_width:310}", "{type:server_links,title:T,button_width:1025}",
                '{type:dialog_list,title:T,dialogs:"#quick_actions"}', '{type:dialog_list,title:T,dialogs:"#nothing"}', "{type:dialog_list,title:T,dialogs:server_links}",
                "{type:dialog_list,title:T,dialogs:[server_links]}", "{type:dialog_list,title:T,dialogs:[]}", "{type:dialog_list,title:T,dialogs:[server_links,custom_options],columns:1,button_width:99}",
                "{type:dialog_list,title:T,dialogs:[server_links,{type:notice,title:In}],exit_action:{label:X},pause:0b,can_close_with_escape:0b}", "{type:dialog_list,title:T,dialogs:[nothing]}")
        dialogs("{type:notice,title:T,action:%}", '{label:{translate:"gui.ok"}}', '{label:{translate:"gui.ok"},width:151}', "{label:G,tooltip:H,width:1024}", "{label:G,width:1025}", "{label:G,width:0}", "{}")
        dialogs("{type:notice,title:T,action:{label:G,action:%}}", '{type:run_command,command:"/say hi"}', '{type:"minecraft:suggest_command",command:"x"}', '{type:open_url,url:"https://example.com/a?b=c"}',
                "{type:change_page,page:2}", "{type:copy_to_clipboard,value:x}", "{type:show_dialog,dialog:server_links}", "{type:show_dialog,dialog:{type:notice,title:In}}", "{type:custom,id:x}",
                "{type:custom,id:x,payload:{b:1,a:[1b,2b]}}", '{type:"dynamic/run_command",template:"say $(a) 5$"}', '{type:"dynamic/run_command",template:"say"}', '{type:"dynamic/run_command",template:"$(a"}',
                '{type:"dynamic/run_command",template:"$(a b)"}', '{type:"dynamic/run_command",template:"$()"}', '{type:"dynamic/custom",id:"a:b"}', '{type:"dynamic/custom",id:"a:b",additions:{z:1,a:"x"}}',
                '{type:"dynamic/custom",id:"a:b",additions:3}', '{type:open_file,path:"x"}', "{type:run_command}", "{type:other}")
        dialogs("{type:notice,title:T,body:%}", "{type:plain_message,contents:C}", "[{type:plain_message,contents:C,width:200}]", "[{type:plain_message,contents:C,width:100},{type:plain_message,contents:D}]",
                "{type:item,item:stone}", '{type:item,item:{id:diamond_sword,count:2,components:{damage:3}},description:D,show_decorations:0b,show_tooltip:0b,width:1,height:256}',
                "{type:item,item:stone,description:{contents:D,width:200}}", "{type:item,item:stone,description:{contents:D,width:5}}", '{type:item,item:stone,description:{text:D,color:red}}', "{type:item,item:air}",
                "{type:item,item:stone,width:257}", "{type:item,item:stone,description:{}}", "{type:plain_message}", "{type:other}", "x")
        dialogs("{type:notice,title:T,inputs:[%]}", "{type:boolean,key:k,label:L}", "{type:boolean,key:k,label:L,initial:1b,on_true:y,on_false:n}",
                "{type:number_range,key:k,label:L,start:0,end:10}", '{type:number_range,key:k,label:L,start:10,end:0,initial:5,step:0.5,width:100,label_format:"f"}', "{type:number_range,key:k,label:L,start:0,end:1,initial:2}",
                "{type:number_range,key:k,label:L,start:0,end:1,step:0}", "{type:number_range,key:k,label:L,start:0}", "{type:single_option,key:k,label:L,options:[a,{id:b,display:B,initial:1b},{id:c}],label_visible:0b,width:9}",
                "{type:single_option,key:k,label:L,options:[]}", "{type:single_option,key:k,label:L,options:[{id:a,initial:1b},{id:b,initial:1b}]}", "{type:text,key:k,label:L}",
                "{type:text,key:k,label:L,initial:abc,max_length:3,label_visible:0b,multiline:{max_lines:4,height:512},width:9}", "{type:text,key:k,label:L,multiline:{}}", "{type:text,key:k,label:L,multiline:{height:513}}",
                "{type:text,key:k,label:L,initial:abc,max_length:2}", '{type:text,key:"a b",label:L}', '{type:text,key:"",label:L}', "{type:text,label:L}", "{type:other,key:k,label:L}", "x")
        p.console("dialog clear @a")
    return out
