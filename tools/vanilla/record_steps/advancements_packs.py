# SPDX-License-Identifier: GPL-3.0-or-later
"""Advancements of data packs (docs/conventions/records.md, "Advancements"): a tree of ten as a client is told of it, what one gives, some
forty conditions that no advancement of the jar's has - each with what does not meet it, then with what does -, files that are wrong,
and what a /reload leaves of what was earned.

Where one lies among its siblings is each run's own on a vanilla server: of its place there is how far to the right it is, and of the tree of
ten whose every node has one below it all of it. The first packet behind a /reload tells ours a few players a tick: what is recorded waits
for it."""
import json
import shutil
import struct

import mcproto as mc
from record_steps import packs
from record_steps.packs import META, off, packs_folder, told, write

PARTS = {"apacks_tree", "apacks_gives", "apacks_asks", "apacks_wrong", "apacks_reload"}
NEVER = {"a": {"trigger": "minecraft:impossible"}}


def anew(p, name: str) -> None:
    """The packs are read; and this one is on, though the part before has put it off: a pack that was put off stays so."""
    packs.anew(p)
    if f"file/{name}" in json.dumps(told(p, "datapack list available")):
        told(p, f'datapack enable "file/{name}"')
    assert f"file/{name}" in json.dumps(told(p, "datapack list enabled")), "the pack is not on"


def put(p, files: dict, name: str = "mine") -> None:
    """The pack is these files and nothing else, by their paths under data/x/; and it is read."""
    shutil.rmtree(packs_folder() / name, ignore_errors=True)
    write(name, {f"data/x/{path}.{'mcfunction' if path.startswith('function/') else 'json'}": what for path, what in files.items()})
    anew(p, name)


def advancements(files: dict) -> dict:
    return {f"advancement/{name}": what for name, what in files.items()}


def shown(title, icon: str = "minecraft:stick", **more) -> dict:
    return {"icon": {"id": icon}, "title": title, "description": "of it", **more}


def mine(c) -> dict:
    """What its client has of the pack's, and what is met."""
    return {n: sorted(k for k, met in it["criteria"].items() if met) for n, it in c.advancements.items() if n.startswith("x:")}


def made(c, mark: int) -> list:
    return [m[1] for m in c.chat[mark:] if m[0] == "system" and isinstance(m[1], dict) and str(m[1].get("translate")).startswith("chat.type.advancement.")]


def has(p, name: str, who: str) -> bool:
    asks = name.split(" ")
    met = f"{{{asks[1]}=true}}" if len(asks) > 1 else "true"
    said = told(p, f"execute if entity @a[name={who},advancements={{{asks[0]}={met}}}]")
    return said[0].get("translate", "").startswith("commands.execute.conditional.pass")      # (..._count)


def tree(p) -> list:
    out = p.steps("apacks_tree")
    a, b = p.a, p.b
    line = ["root", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine"]
    files = {name: {"parent": f"x:{above}", "display": shown(name.title()), "criteria": NEVER} for above, name in zip(line, line[1:])}
    files["root"] = {"display": {"icon": {"id": "minecraft:diamond", "count": 3, "components": {"minecraft:rarity": "epic"}},
                                 "title": {"text": "The root", "color": "gold"}, "description": ["It ", {"text": "begins", "bold": True}],
                                 "background": "x:gui/mine", "show_toast": False}, "criteria": NEVER, "sends_telemetry_event": True}
    files["two"]["display"] |= {"frame": "goal", "announce_to_chat": False}
    files["three"]["display"] |= {"frame": "challenge", "title": {"translate": "advancements.story.root.title", "italic": True}}
    files["four"]["display"] |= {"hidden": True}
    files["five"].pop("display")                                # (one that has none, in the middle of them)
    files["six"] |= {"criteria": {"p": NEVER["a"], "q": NEVER["a"], "r": NEVER["a"]}, "requirements": [["p", "q"], ["r"]]}
    files |= {"side": {"parent": "x:root", "display": shown("Side"), "criteria": NEVER},
              "lost": {"parent": "x:nobody", "display": shown("Lost"), "criteria": NEVER},
              "round": {"parent": "x:about", "criteria": NEVER}, "about": {"parent": "x:round", "criteria": NEVER}}
    put(p, advancements(files))
    for _ in range(20):
        p.sync()

    def step(name: str, line: str) -> None:
        marks, tells, slid = len(b.advancement_packets), len(b.chat), len(b.toasts)
        said = told(p, line)
        p.run(1)
        packets = [k for k in b.advancement_packets[marks:] if any(n.startswith("x:") for part in ("added", "removed", "progress") for n in k[part])]
        out.append((name, {"said": said, "has": mine(b), "of the first": {n: v for n, v in b.advancements.items() if n in ("x:root", "x:six", "x:three")},
                           "lies": [{n: at[0] for n, at in k["at"].items() if n.startswith("x:")} for k in packets],
                           "gone": [sorted(k["removed"]) for k in packets], "made": made(b, tells),
                           "slid in": sorted(n for what, n in b.toasts[slid:] if what == "advancement")}))
    step("the root", f"advancement grant {b.name} only x:root")
    for name in line[1:]:
        step(name, f"advancement grant {b.name} only x:{name}" + (" p" if name == "six" else ""))
    step("six, another of the same list", f"advancement grant {b.name} only x:six q")
    step("six, whole", f"advancement grant {b.name} only x:six r")
    step("one that is lost", f"advancement grant {b.name} only x:lost")
    step("all from one that is lost", f"advancement grant {b.name} through x:lost")
    step("one of two that are each other's", f"advancement grant {b.name} only x:round")
    step("all below three taken back", f"advancement revoke {b.name} from x:three")
    step("up to four", f"advancement grant {b.name} until x:four")
    step("all taken back", f"advancement revoke {b.name} from x:root")
    b.send("seen_advancements", mc.varint(0) + mc.mc_str("x:root"))
    p.sync()
    out.append(("the tab of its root", {"tab": b.selected_tab}))
    # A chain alone: where each lies, whole.
    files.pop("side")
    put(p, advancements(files))
    for _ in range(20):
        p.sync()
    marks = len(b.advancement_packets)
    told(p, f"advancement grant {b.name} from x:root")
    p.run(1)
    out.append(("a chain", {"lies": {n: at for k in b.advancement_packets[marks:] for n, at in k["at"].items() if n.startswith("x:")}}))
    off(p, "mine")
    for _ in range(20):
        p.sync()
    out.append(("without the pack", {"has": mine(b), "said": told(p, f"advancement grant {b.name} only x:root")}))
    return out


def gives(p) -> list:
    out = p.steps("apacks_gives")
    a, b = p.a, p.b
    p.console("scoreboard objectives add n dummy")
    coal = {"pools": [{"rolls": 1, "entries": [{"type": "minecraft:item", "name": "minecraft:coal", "modifier": {"type": "minecraft:set_count", "count": 5}}]}]}
    files = {name: {"display": shown(name, background="x:a"), "criteria": NEVER, "rewards": rewards} for name, rewards in {
        "points": {"experience": 30}, "fewer": {"experience": -10}, "stacks": {"loot": ["x:coal", coal]}, "of_the_jars": {"loot": "minecraft:blocks/diamond_block"},
        "recipes": {"recipes": ["minecraft:anvil", "x:nothing", "minecraft:beacon"]}, "runs": {"function": "x:runs"}, "nobodys": {"function": "x:nothing"},
        "all": {"experience": 3, "loot": "x:coal", "recipes": ["minecraft:lodestone"], "function": "x:runs"}}.items()}
    files["given"] = {"display": shown("given", background="x:a"), "criteria": {"a": {"trigger": "minecraft:inventory_changed", "conditions": {
        "items": [{"items": "minecraft:beacon"}]}}}, "rewards": {"function": "x:runs"}}
    files["chain"] = {"display": shown("chain", background="x:a"), "criteria": NEVER, "rewards": {"function": "x:chain"}}
    files["parts"] = {"display": shown({"translate": "biome.minecraft.taiga", "extra": [" ", {"text": "Farmer", "bold": True}]}, background="x:a"), "criteria": NEVER}
    files["words"] = {"display": shown(["one", " and ", {"text": "two", "color": "red"}], background="x:a"), "criteria": NEVER}

    def one_of(item: str) -> dict:
        return {"pools": [{"rolls": 1, "entries": [{"type": "minecraft:item", "name": f"minecraft:{item}"}]}]}
    # Two that each give what the other one asks for, and take themselves back; and three that give what the next one asks for.
    for item, given in (("dirt", "stone"), ("stone", "dirt"), ("flint", "clay_ball"), ("clay_ball", "brick"), ("brick", "bowl")):
        rewards = {"loot": one_of(given)} | ({"function": f"x:{item}"} if item in ("dirt", "stone") else {})
        files[item] = {"display": shown(item, background="x:a"), "rewards": rewards, "criteria": {"a": {"trigger": "minecraft:inventory_changed", "conditions": {
            "items": [{"items": f"minecraft:{item}"}]}}}}
    put(p, advancements(files) | {
        "loot_table/coal": coal,
        "function/runs": ["scoreboard players add @s n 1", 'tellraw @a "it runs"', "say as it", "execute if entity @s[gamemode=creative] run scoreboard players add @s n 10"],
        "function/dirt": ["clear @s dirt", "advancement revoke @s only x:dirt", "scoreboard players add @s n 100"],
        "function/stone": ["clear @s stone", "advancement revoke @s only x:stone", "scoreboard players add @s n 1000"],
        "function/chain": ["scoreboard players add @s n 100", "advancement grant @s only x:runs", "scoreboard players add @s n 1000"]})

    def step(name: str, *lines: str) -> None:
        tells, books = len(b.chat), len(b.book_packets)
        for line in ("clear {0}", "experience set {0} 0 levels", "experience set {0} 0 points", "experience add {0} 20 points", "recipe take {0} minecraft:anvil",
                     "recipe take {0} minecraft:beacon", "recipe take {0} minecraft:lodestone", "scoreboard players set {0} n 0", "advancement revoke {0} everything"):
            p.console(line.format(b.name))
        p.run(1)
        tells, books = len(b.chat), len(b.book_packets)
        said = [told(p, line.format(b.name)) for line in lines]
        p.run(2)
        out.append((name, {"said": said, "points": b.xp, "stacks": sorted([s[0], s[1]] for s in b.slots if s),
                           "chat": [m[1] for m in b.chat[tells:] if m[0] in ("system", "disguised")], "score": told(p, f"scoreboard players get {b.name} n"),
                           "recipes": sorted(len(k["added"]) for k in b.book_packets[books:] if k["added"])}))
    for name in files:
        if name not in ("given", "dirt", "stone", "flint", "clay_ball", "brick"):
            step(name, "advancement grant {0} only x:" + name)
    step("given", "give {0} beacon")
    # (Who of two that stand in one place takes what lies there is chance on a vanilla server: they tick in the order they were connected in, and
    # this probe connects both at once. So one steps aside.)
    p.console(f"execute at {a.name} run tp {a.name} ~8 ~ ~")
    p.run(3)
    for item in ("dirt", "flint"):
        step(f"one after another: {item}, by a command", f"give {{0}} {item}")
        # (What a command brought about gives its loot behind that command here, so who is announced first is another - records.md, "Where this
        # differs": who is, and what else is said, is compared.)
        out[-1][1]["chat"].sort(key=json.dumps)
        step(f"one after another: {item}, that is picked up", f"execute at {{0}} run summon item ~ ~ ~ {{{{Item:{{{{id:{item}}}}}}}}}")
    p.console(f"tp {a.name} {b.name}")
    p.run(3)
    step("through a function", "advancement grant {0} only x:chain", "advancement revoke {0} only x:runs", "advancement grant {0} only x:runs")
    # One that takes itself back, with every tick: of so many ticks.
    put(p, {"advancement/tick": {"criteria": {"a": {"trigger": "minecraft:tick"}}, "rewards": {"function": "x:tick"}},
            "function/tick": ["advancement revoke @s only x:tick", "scoreboard players add @s ticks 1"]})
    p.console("scoreboard objectives add ticks dummy")
    p.run(3)
    was = told(p, f"scoreboard players get {b.name} ticks")
    p.run(20)
    now = told(p, f"scoreboard players get {b.name} ticks")
    ran = now[0]["with"][1] - was[0]["with"][1]
    out.append(("one that takes itself back", {"runs in every tick": 20 <= ran <= 60, "toasts": [n for what, n in b.toasts if n == "x:tick"], "has": has(p, "x:tick", b.name)}))
    p.console("scoreboard objectives remove ticks")
    off(p, "mine")
    return out


def me(**predicate) -> dict:
    return {"type": "minecraft:entity_properties", "entity": "this", "predicate": {f"minecraft:{k.replace('__', '/')}": v for k, v in predicate.items()}}


def asks(p) -> list:
    """Each of them, before and behind what does not meet it and what does."""
    out = p.steps("apacks_asks")
    b = p.b
    who = b.name
    p.console("scoreboard objectives add n dummy")
    at = lambda dx, dy, dz: p.w(dx, dy, dz)       # noqa: E731
    x, y, z = p.at(0, 1, 0)

    def one(trigger: str, **conditions) -> dict:
        return {"criteria": {"a": {"trigger": f"minecraft:{trigger}", "conditions": conditions}}}
    cow = f"summon cow {at(1, 1, 3)} {{NoAI:1b,Tags:[c],Health:500f,attributes:[{{id:max_health,base:500}}],CustomName:Bess}}"
    pig = f"summon pig {at(1, 1, 3)} {{NoAI:1b,Tags:[c]}}"
    away = "kill @e[tag=c]"
    # name -> (the advancement, lines that do not meet it, lines that do). @ is the player.
    cases = {
        "a count": (one("inventory_changed", items=[{"items": "minecraft:coal", "count": {"min": 7}}]), ["give @ coal 6", "give @ stick 20"], ["give @ coal"]),
        "a count of anything": (one("inventory_changed", items=[{"count": {"min": 30, "max": 40}}]), ["give @ coal 6", "give @ stick 20"], ["give @ flint 33"]),
        "data of its own": (one("inventory_changed", items=[{"predicates": {"minecraft:custom_data": {"k": 1}}}]), ["give @ stick[custom_data={k:1}]"],
                            ["give @ stick[custom_data={k:1b,m:3}]"]),      # (1 of a file is a byte)
        "a name": (one("inventory_changed", items=[{"components": {"minecraft:custom_name": "Mine"}}]), ["give @ stick[custom_name=Yours]"], ["give @ stick[custom_name=Mine]"]),
        "how many are full": (one("inventory_changed", slots={"full": {"min": 2}}), ["give @ ender_pearl 16", "give @ stick 63"], ["give @ stick"]),
        "how many are empty": (one("inventory_changed", slots={"empty": {"max": 38}}), ["give @ coal", "give @ stick"], ["give @ flint"]),
        "two stacks": (one("inventory_changed", items=[{"items": "minecraft:coal"}, {"items": "minecraft:flint", "count": 3}]), ["give @ flint 3"], ["give @ coal"]),
        "nothing": (one("inventory_changed", items=[{"items": "minecraft:coal"}, {"items": []}]), ["give @ coal"], []),
        "a score": (one("inventory_changed", player={"type": "minecraft:entity_scores", "entity": "this", "scores": {"n": {"min": 5}}}),
                    ["scoreboard players set @ n 4", "give @ stone"], ["scoreboard players set @ n 5", "give @ stone"]),
        "a predicate by its name": (one("inventory_changed", player="x:is_tagged"), ["give @ stone"], ["tag @ add blue", "give @ stone"]),
        "not a predicate": (one("inventory_changed", player={"type": "minecraft:inverted", "term": "x:is_tagged"}), ["tag @ add blue", "give @ stone"], ["tag @ remove blue", "give @ stone"]),
        "another advancement": (one("inventory_changed", player=me(type_specific__player={"advancements": {"minecraft:end/root": True}})), ["give @ stone"],
                                ["advancement grant @ only minecraft:end/root", "give @ stone"]),
        "a level and a mode": (one("inventory_changed", player=me(type_specific__player={"level": {"min": 3}, "gamemode": ["creative"]})), ["experience set @ 2 levels", "give @ stone"],
                               ["experience set @ 3 levels", "give @ stone"]),
        "a flower": (one("enter_block", blocks="minecraft:dandelion"), [f"setblock {at(0, 1, 0)} poppy"], [f"setblock {at(0, 1, 0)} dandelion"]),
        "a block with a property": (one("enter_block", state={"half": "upper"}), [f"setblock {at(0, 1, 0)} sunflower[half=lower]"], [f"setblock {at(0, 1, 0)} sunflower[half=upper]"]),
        "a tag of who dies": (one("player_killed_entity", entity=me(nbt="{Tags:[c,boss]}")), [pig, "damage @e[tag=c,limit=1] 99 player_attack by @"],
                              [away, pig.replace("[c]", "[c,boss]"), "damage @e[tag=c,limit=1] 99 player_attack by @"]),
        "how it died": (one("player_killed_entity", killing_blow={"is_direct": True, "tags": [{"id": "#minecraft:is_projectile", "expected": False}]}),
                        [pig, "damage @e[tag=c,limit=1] 99 arrow by @"], [away, pig, "damage @e[tag=c,limit=1] 99 player_attack by @"]),
        "whom one hurts": (one("player_hurt_entity", entity=me(entity_type="minecraft:cow", components={"minecraft:custom_name": "Bess"}), damage={"taken": {"min": 3}}),
                           [cow, "damage @e[tag=c,limit=1] 2 player_attack by @"], [away, cow, "damage @e[tag=c,limit=1] 4 player_attack by @"]),
        "by whom one is hurt": (one("entity_hurt_player", damage={"source_entity": {"minecraft:entity_type": "minecraft:cow"}, "taken": {"max": 3}}),
                                ["gamemode survival @", pig, "damage @ 2 mob_attack by @e[tag=c,limit=1]"], [away, cow, "damage @ 2 mob_attack by @e[tag=c,limit=1]"]),
        "an effect so strong": (one("effects_changed", effects={"minecraft:speed": {"amplifier": {"min": 2}, "visible": True}}), ["effect give @ speed 9 1"], ["effect give @ speed 9 2"]),
        "one that is long": (one("effects_changed", effects={"minecraft:haste": {"duration": {"min": 900}}}), ["effect give @ haste 9"], ["effect give @ haste 99"]),
        "from where": (one("changed_dimension", **{"from": "minecraft:the_nether"}), [f"execute in the_nether run tp @ {x} 60 {z}"], [f"execute in overworld run tp @ {x + 0.5} {y} {z + 0.5}"]),
        "what is ridden": (one("started_riding", player=me(vehicle={"minecraft:entity_type": "minecraft:pig", "minecraft:entity_tags": {"any_of": ["boss"]}})),
                           [pig, "ride @ mount @e[tag=c,limit=1]", "ride @ dismount"], [away, pig.replace("[c]", "[c,boss]"), "ride @ mount @e[tag=c,limit=1]", "ride @ dismount"]),
        "a recipe, of somebody": (one("recipe_unlocked", recipes=["minecraft:anvil", "minecraft:beacon"], player=me(entity_tags={"any_of": ["blue"]})),
                                  ["recipe take @ minecraft:anvil", "recipe take @ minecraft:beacon", "recipe give @ minecraft:anvil"], ["tag @ add blue", "recipe give @ minecraft:beacon"]),
        "where it is": (one("location", player=me(location={"position": {"x": {"min": x + 3}}, "block": {"blocks": "minecraft:air"}, "can_see_sky": True})), [], [f"tp @ {x + 4.5} {y} {z + 0.5}"]),
        "what is beneath it": (one("location", player=me(stepping_on={"block": {"blocks": "minecraft:glass"}})), [f"setblock {at(0, 0, 0)} stone"], [f"setblock {at(0, 0, 0)} glass"]),
        "its team": (one("tick", player=me(team="mine")), ["team add mine", "team add yours", "team join yours @"], ["team join mine @"]),
        "a slot": (one("tick", player=me(slots={"hotbar.3": {"items": "minecraft:clock"}})), ["item replace entity @ hotbar.4 with clock"], ["item replace entity @ hotbar.3 with clock"]),
        "what the time is": (one("tick", player={"type": "minecraft:time_check", "clock": "minecraft:overworld", "period": 24000, "value": {"min": 13000, "max": 14000}}), ["time set 1000"], ["time set 13500"]),
        "a number of a storage": (one("tick", player={"type": "minecraft:int_value_check", "value": {"type": "minecraft:storage", "storage": "x:s", "path": "v"}, "test": {"min": 4}}),
                                  ["data merge storage x:s {v:3}"], ["data merge storage x:s {v:4}"]),
        "how high it levitates": (one("levitation", duration={"min": 10}, distance={"y": {"max": 50}}), ["effect give @ levitation 1", "effect clear @ levitation"], ["effect give @ levitation 9"]),
        "what is worn": (one("tick", player=me(equipment={"head": {"items": "minecraft:diamond_helmet", "predicates": {"minecraft:damage": {"damage": {"min": 5}}}}})),
                         ["item replace entity @ armor.head with diamond_helmet[damage=4]"], ["item replace entity @ armor.head with diamond_helmet[damage=6]"]),
    }
    names = {title: f"c{i}" for i, title in enumerate(cases)}
    put(p, advancements({names[t]: what for t, (what, _, _) in cases.items()}) | {"predicate/is_tagged": me(entity_tags={"any_of": ["blue"]})})
    p.console("gamerule minecraft:show_advancement_messages false")

    def settled() -> None:
        for _ in range(3):                      # (long enough for one that asks for ten ticks of something)
            p.run(5)
        for _ in range(24 if place else 0):     # (where somebody is is asked in every twentieth of its ticks)
            p.lock.mark()

    def do(line: str) -> None:
        before = len(b.respawns)
        p.console(line.replace("@e", "\0").replace("@", who).replace("\0", "@e"))
        if "execute in" in line:
            for _ in range(100):
                if len(b.respawns) > before:
                    break
                p.sync()
            p.sync()
            p.lock.chunks(b)
            b.send("player_loaded")
            p.sync()
        elif line.startswith("tp @"):           # ...and its client says that it stands there
            p.sync()
            b.send("move_player_pos", struct.pack(">dddB", *b.pos, True))
            p.sync()
    for title, (what, no, yes) in cases.items():
        name = f"x:{names[title]}"
        place = what["criteria"]["a"]["trigger"].endswith("location")
        for line in ("gamemode creative @", "clear @", "effect clear @", "tag @ remove blue", "ride @ dismount", away, f"tp @ {x + 0.5} {y} {z + 0.5} 0 0",
                     "scoreboard players reset @ n", "advancement revoke @ everything", "experience set @ 0 levels", f"fill {at(-1, 1, -1)} {at(5, 2, 5)} air"):
            do(line)
        p.run(2)
        p.console(f"advancement revoke {who} only {name}")
        found = []
        for lines in (no, yes):
            for line in lines:
                do(line)
            settled()
            found.append(has(p, name, who))
        out.append((title, {"without": found[0], "with": found[1]}))

    # ---- what a hand does
    hands = {
        "a lever by its place": one("default_block_use", location={"type": "minecraft:location_check", "offsetX": 1, "predicate": {"block": {"blocks": "minecraft:glass"}}}),
        "what it was done with": one("any_block_use", location={"type": "minecraft:match_tool", "predicate": {"items": "minecraft:stick", "count": 4}}),
        "a chest and what is in it": one("default_block_use", location={"type": "minecraft:location_check", "predicate": {"block": {"nbt": "{lock:{items:'minecraft:stone'}}"}}}),
        "in the dark": one("placed_block", location={"type": "minecraft:location_check", "offsetY": 1, "predicate": {"light": {"light": {"max": 7}}}}),
        "a block of some state": one("placed_block", location={"type": "minecraft:match_block", "blocks": "#minecraft:logs", "state": {"axis": "x"}}),
        "whom it is held out to": one("player_interacted_with_entity", item={"items": "minecraft:stick"}, entity=me(predicates={"minecraft:custom_data": {}}, flags={"is_baby": True})),
        "loot of its own": one("player_generates_container_loot", loot_tables=["x:none_of_it", "x:chest"]),
    }
    put(p, advancements({f"h{i}": what for i, what in enumerate(hands.values())}) | {"loot_table/chest": {}, "loot_table/none_of_it": {}, "loot_table/other": {}})
    names = {title: f"x:h{i}" for i, title in enumerate(hands)}
    seq = [7000]

    def hold(item: str | None, count: int = 1) -> None:
        b.send("set_carried_item", struct.pack(">h", 0))
        b.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(mc.ITEM[item] if item else 0, count if item else 0))
        p.sync()

    def point(dx: int, dy: int, dz: int, face: int = 1) -> None:
        seq[0] += 1
        b.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*p.at(dx, dy, dz)) + mc.varint(face) + struct.pack(">fff", 0.5, 1.0, 0.5) + b"\x00\x00" + mc.varint(seq[0]))
        p.sync()
        if b.window:
            b.send("container_close", mc.varint(b.window["id"]))
            b.window = b.cursor = None
        p.run(1)

    def look(title: str, *steps) -> None:
        found = []
        for step in steps:
            step()
            p.run(1)
            found.append(has(p, names[title], who))
        out.append((title, {"without": found[0], "with": found[1]}))
    for line in (f"tp @ {x + 0.5} {y} {z + 0.5} 0 0", "clear @", f"fill {at(-1, 1, -1)} {at(5, 3, 5)} air", f"setblock {at(2, 1, 0)} stone", f"setblock {at(2, 2, 0)} lever[face=floor]"):
        do(line)
    p.run(1)
    look("a lever by its place", lambda: point(2, 2, 0), lambda: (do(f"setblock {at(3, 2, 0)} glass"), point(2, 2, 0)))
    look("what it was done with", lambda: (hold("kStick", 3), point(2, 2, 0)), lambda: (hold("kStick", 4), point(2, 2, 0)))
    hold(None)
    do(f"setblock {at(0, 1, 2)} chest")
    look("a chest and what is in it", lambda: point(0, 1, 2), lambda: (do(f"setblock {at(0, 1, 2)} chest{{lock:{{items:'minecraft:stone'}}}} replace"), point(0, 1, 2)))
    do(f"fill {at(-1, 1, -1)} {at(5, 3, 5)} air")
    look("a block of some state", lambda: (hold("kOakLog"), point(2, 0, 1)), lambda: (do(f"setblock {at(2, 1, 1)} stone"), hold("kOakLog"), point(2, 1, 1, 4)))
    do(f"fill {at(-1, 1, -1)} {at(5, 3, 5)} air")
    look("in the dark", lambda: (hold("kStone"), point(2, 0, 1)), lambda: (do(f"fill {at(1, 1, 1)} {at(5, 5, 5)} stone hollow"), do(f"setblock {at(3, 1, 3)} air"), p.run(2),
                                                                           do(f"tp @ {x + 2.5} {y} {z + 2.5}"), hold("kStone"), point(3, 0, 3)))
    do(f"fill {at(-1, 1, -1)} {at(5, 5, 5)} air")
    do(f"tp @ {x + 0.5} {y} {z + 0.5} 0 0")

    def touch(tag: str) -> None:
        do(away)
        mark = set(b.entities)
        do(f"summon cow {at(0, 1, 2)} {{NoAI:1b,Tags:[c],{tag}}}")
        p.run(2)
        for eid in set(b.entities) - mark:
            b.send("interact", mc.interact(eid))
        p.run(1)
    hold("kStick")
    look("whom it is held out to", lambda: touch("data:{a:1}"), lambda: touch("data:{a:1},Age:-9000"))
    do(away)
    hold(None)
    look("loot of its own", lambda: (do(f"setblock {at(0, 1, 2)} chest{{LootTable:'x:other'}} replace"), point(0, 1, 2)),
         lambda: (do(f"setblock {at(0, 1, 2)} chest{{LootTable:'x:chest'}} replace"), point(0, 1, 2)))
    for line in (f"fill {at(-1, 0, -1)} {at(5, 5, 5)} air", f"fill {at(-1, 0, -1)} {at(5, 0, 5)} grass_block", "gamemode creative @", "clear @", "team remove mine", "team remove yours",
                 "gamerule minecraft:show_advancement_messages true", "data remove storage x:s v", "time set 6000"):
        do(line)
    off(p, "mine")
    return out


def wrong(p) -> list:
    """Files that are none: a reload says that it failed, and what there was stays. And some that look so and are taken."""
    out = p.steps("apacks_wrong")
    root = {"background": "x:a"}
    files = {
        "no criteria": {"rewards": {}}, "criteria of nothing": {"criteria": {}}, "a criterion without a trigger": {"criteria": {"a": {}}},
        "a trigger there is not": {"criteria": {"a": {"trigger": "x:mine"}}}, "conditions left out": {"criteria": {"a": {"trigger": "minecraft:tick"}}},
        "a recipe's without a recipe": {"criteria": {"a": {"trigger": "minecraft:recipe_unlocked"}}},
        "a recipe there is not": {"criteria": {"a": {"trigger": "minecraft:recipe_unlocked", "conditions": {"recipes": "x:none"}}}},
        "a table there is not": {"criteria": {"a": {"trigger": "minecraft:player_generates_container_loot", "conditions": {"loot_tables": "x:none"}}}},
        "a predicate there is not": {"criteria": {"a": {"trigger": "minecraft:tick", "conditions": {"player": "x:none"}}}},
        "a field nobody asks": {"criteria": {"a": {"trigger": "minecraft:tick", "conditions": {"nobody": 1}}}, "nobody": 2},
        "a range the wrong way": {"criteria": {"a": {"trigger": "minecraft:construct_beacon", "conditions": {"level": {"min": 3, "max": 2}}}}},
        "a tree without a background": {"display": shown("t"), "criteria": NEVER}, "a background that is not a root's": {"parent": "x:good", "display": shown("t", **root), "criteria": NEVER},
        "a display without an icon": {"display": {"title": "t", "description": "d", **root}, "criteria": NEVER}, "an icon of air": {"display": shown("t", "minecraft:air", **root), "criteria": NEVER},
        "an icon by its name": {"display": {"icon": "minecraft:stick", "title": "t", "description": "d", **root}, "criteria": NEVER},
        "a title that is none": {"display": shown({"x": 1}, **root), "criteria": NEVER}, "a frame there is not": {"display": shown("t", frame="wide", **root), "criteria": NEVER},
        "a list of nothing": {"criteria": NEVER, "requirements": [["a"], []]}, "requirements of another": {"criteria": NEVER, "requirements": [["b"]]},
        "no requirements": {"criteria": NEVER, "requirements": []}, "one asked for twice": {"criteria": NEVER, "requirements": [["a", "a"], ["a"]]},
        "loot there is not": {"criteria": NEVER, "rewards": {"loot": "x:none"}}, "a function there is not": {"criteria": NEVER, "rewards": {"function": "x:none"}},
        "a recipe to give there is not": {"criteria": NEVER, "rewards": {"recipes": ["x:none"]}}, "points in words": {"criteria": NEVER, "rewards": {"experience": "many"}},
        "a parent there is not": {"parent": "x:none", "criteria": NEVER}, "its own parent": {"parent": "x:it", "criteria": NEVER},
    }
    good = {"data/x/advancement/good.json": {"criteria": NEVER}}

    def read(name: str, who: str, *of: str) -> None:
        """A reload, what it says, and which there are then: granted to nobody, only named."""
        mark = len(p.a.chat)
        told(p, "reload")
        told(p, "datapack list available")
        said = [m for m in p.a.said(mark) if "datapack.list" not in json.dumps(m) and not (m.get("translate") == "chat.type.admin" and "Server" in json.dumps(m))]
        out.append((name, {"said": said, "there": [told(p, f"advancement revoke {who} only {n}") for n in of]}))
    for name, what in files.items():
        shutil.rmtree(packs_folder() / "wrong", ignore_errors=True)
        write("wrong", good)
        anew(p, "wrong")
        write("wrong", {"data/x/advancement/it.json": what})
        read(name, p.b.name, "x:good", "x:it")
    # A filter that takes one of the jar's recipes: one of the jar's advancements asks for it (of the pack that takes both nothing is wrong).
    shutil.rmtree(packs_folder() / "wrong", ignore_errors=True)
    write("wrong", good)
    anew(p, "wrong")
    torch, its = r"^recipe/torch\.json", r"^advancement/recipes/decorations/torch\.json"
    for name, paths in (("a filter over a recipe that is asked for", [torch]), ("...and over who asks", [torch, its])):
        write("wrong_filter", {}, {"pack": {"description": "d", **META}, "filter": {"block": [{"path": path} for path in paths]}})
        read(name, p.b.name, "x:good", "minecraft:recipes/decorations/torch")
    off(p, "wrong_filter")
    shutil.rmtree(packs_folder() / "wrong_filter", ignore_errors=True)
    off(p, "wrong")
    shutil.rmtree(packs_folder() / "wrong", ignore_errors=True)
    packs.anew(p)
    return out


def reload(p) -> list:
    out = p.steps("apacks_reload")
    b = p.b
    two = {"p": NEVER["a"], "q": NEVER["a"]}

    def step(name: str, *of: str) -> None:
        for _ in range(20):
            p.sync()
        out.append((name, {n: has(p, n, b.name) for n in ("x:kept", "x:half p", "x:half", "x:more a", "x:more", "minecraft:end/root")} | {
            "its client has": mine(b), "the jar's": b.advancements.get("minecraft:end/root", {}).get("criteria")}))
    root = {"display": shown("Kept", background="x:a"), "criteria": NEVER}
    put(p, advancements({"kept": root, "half": {"criteria": two}, "more": {"criteria": NEVER}}))
    for name in ("x:kept", "x:half p", "x:more", "minecraft:end/root"):
        told(p, f"advancement grant {b.name} only {name}")
    step("as it was earned")
    mark = len(b.advancement_packets)
    put(p, advancements({"aaa": {"criteria": NEVER}, "kept": root, "half": {"criteria": {"p": two["p"]}}, "more": {"criteria": NEVER | {"b": NEVER["a"]}}}))
    step("others beside them, one criterion less, one more")
    out.append(("how it is told", {"anew": sum(k["reset"] for k in b.advancement_packets[mark:]), "toasts": [n for what, n in b.toasts if n == "x:kept"][1:]}))
    write("mine", {"data/x/advancement/half.json": {"criteria": {"p": {}}}})
    out.append(("one that is wrong", {"said": told(p, "reload", 2)}))
    step("behind it")
    off(p, "mine")
    step("without the pack")
    write("mine", {"data/x/advancement/half.json": {"criteria": two}})
    told(p, 'datapack enable "file/mine"')
    step("with it again")
    told(p, f"advancement revoke {b.name} everything")
    # One of the jar's that is another now, and one that a filter takes away.
    write("jars", {"data/minecraft/advancement/story/root.json": root}, {"pack": {"description": "d", **META}, "filter": {"block": [{"path": "^advancement/story/mine_stone"}]}})
    anew(p, "jars")
    for name in ("minecraft:story/root", "minecraft:story/mine_stone", "minecraft:story/upgrade_tools"):
        out.append((f"behind a filter: {name}", {"said": told(p, f"advancement grant {b.name} only {name}")}))
    for _ in range(3):
        p.sync()
    out.append(("what is shown of that tree", {"has": sorted(n for n in b.advancements if n.startswith("minecraft:story/"))}))
    off(p, "jars")
    return out


def record(p) -> dict:
    parts = {}
    for name, play in (("apacks_tree", tree), ("apacks_gives", gives), ("apacks_asks", asks), ("apacks_wrong", wrong), ("apacks_reload", reload)):
        if not p.only or name in p.only:
            parts[name] = play(p)
            told(p, f"advancement revoke {p.b.name} everything")
    return parts
