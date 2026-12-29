# SPDX-License-Identifier: GPL-3.0-or-later
"""What the enchantments of a data pack do (docs/conventions/data-packs.md, "What an enchantment does"): each component of
EnchantmentEffectComponents once, each kind of effect once, on both servers. The pack is tools/vanilla/packs/once, which has to lie in the world
from its first start on:

    tools/vanilla/compare.py records_probe -k enchant_ --pack tools/vanilla/packs/once

Nothing in it is drawn: what an effect says between two numbers is one number, and what flies is shot at a wall. So all is compared as it is."""
import json
import struct

import mcproto as mc

PARTS = {"enchant_told", "enchant_hits", "enchant_worn", "enchant_shots", "enchant_goes", "enchant_effects"}
MINE = "probe_enchant:"
SOLID = 'attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:max_health",base:200d}],Health:200f'
SOUNDS = {number: name for name, number in mc.SOUND.items()}
KINDS = ("apply_mob_effect", "change_item_damage", "damage_entity", "explode", "explode_wind", "ignite", "apply_impulse", "apply_exhaustion", "play_sound",
         "replace_block", "replace_disk", "run_function", "run_function_none", "set_block_properties", "spawn_particles", "summon_entity", "summon_lightning")


def as_read(v):
    """Whatever kind of number a tag has it as: a client's codec reads a float of all of them."""
    if isinstance(v, dict):
        return {k: as_read(x) for k, x in v.items()}
    if isinstance(v, (list, tuple)):
        return [as_read(x) for x in v]
    if isinstance(v, (bool, int, float)):
        return struct.unpack(">f", struct.pack(">f", float(v)))[0]
    return v


def words(v) -> str:
    """A line that a command answered with, less how it is dressed: its key and what is put into it."""
    if isinstance(v, (list, tuple)):
        return " ".join(filter(None, map(words, v)))
    if isinstance(v, dict):
        return " ".join(filter(None, (words(v[k]) for k in ("translate", "text", "with", "extra") if k in v)))
    return str(v)


def of_type(c, kind: str) -> list:
    return [e for e in c.entities.values() if e.type == mc.ENTITY_TYPE[kind]]


def record(p) -> dict:
    out = {part: p.steps(part) for part in PARTS if not p.only or part in p.only}
    a, b = p.a, p.b

    def ench(name: str, level: int = 1, more: str = "") -> str:
        return f'[enchantments={{"{MINE}{name}":{level}}}{more}]'

    def clear() -> None:
        for _ in range(2):
            p.console("kill @e[type=!player]")
            p.run(22)
        for c in (a, b):
            p.console(f"clear {c.name}")
            p.console(f"effect clear {c.name}")
        p.console(f"fill {p.w(-6, 0, -6)} {p.w(12, 6, 12)} air")
        p.console(f"fill {p.w(-6, -1, -6)} {p.w(12, -1, 12)} grass_block")
        p.console(f"tp {a.name} {p.w(-2, 0, 0)} -90 0")
        p.console(f"tp {b.name} {p.w(-2, 0, 6)} -90 0")
        p.run(24)

    def said(line: str) -> str:
        return " / ".join(words(x) for x in p.said(a, line)).replace(a.name, "<A>").replace(b.name, "<B>")

    def holds(who, item: str, slot: str = "weapon.mainhand") -> None:
        p.console(f"item replace entity {who.name} {slot} with {item}")
        p.run(24)       # (its arm has rested)

    def pig(tag: str = "", kind: str = "pig") -> None:
        p.console(f'summon {kind} {p.w(0, 0, 0)} {{{SOLID},Tags:["it"]{tag}}}')
        p.run(24)

    def about(*paths: str) -> dict:
        return {path: said(f"data get entity @e[tag=it,limit=1] {path}") for path in paths}

    def tired() -> int:
        return int(said(f"data get entity {a.name} foodExhaustionLevel 100").split()[-1])

    def strike(who=None) -> None:
        who = who or a
        (one,) = [e for e in who.entities.values() if e.type in (mc.ENTITY_TYPE["kPig"], mc.ENTITY_TYPE["kHusk"])]
        who.send_together(("attack", mc.varint(one.id)), ("punch",))
        p.run(2)

    def heard(c, mark: int) -> list:
        return [(SOUNDS[s[0]] if isinstance(s[0], int) else str(s[0]), s[1]) for s in c.heard[mark:]]

    p.console("scoreboard objectives add enchant dummy")
    p.console("difficulty normal")
    p.console("gamerule natural_health_regeneration false")     # (it comes with a count of ticks that is no step's)

    if "enchant_told" in out:
        for kind in ("enchantment", "damage_type"):
            told = {name: v for name, v in b.told_of["minecraft:" + kind].items() if name.startswith(MINE)}
            for name in sorted(told):
                out["enchant_told"].append((f"{kind} {name}", {"told": as_read(told[name])}))

    if "enchant_hits" in out:
        steps = out["enchant_hits"]
        for name, item, level, kind in (("plain", "stick", 0, "pig"), ("damage", "stick", 1, "pig"), ("damage", "stick", 2, "husk"), ("knockback", "stick", 2, "pig"),
                                        ("armor_effectiveness", "stick", 1, "husk"), ("item_damage", "iron_sword", 1, "pig"), ("post_piercing", "iron_sword", 1, "pig"),
                                        ("answers", "stick", 1, "pig")):
            clear()
            p.console(f"gamemode survival {a.name}")
            holds(a, item + (ench(name, level) if level else ""))
            pig(',equipment:{chest:{id:"diamond_chestplate"},head:{id:"diamond_helmet"}}' if kind == "husk" else "", kind)
            mark = len(a.entity_log)
            strike()
            steps.append((f"{name} {level} on a {kind}", {
                "health": about("Health"), "worn": said(f"data get entity {a.name} SelectedItem.components.minecraft:damage"), "tags": said(f"tag {a.name} list"),
                "score": said("scoreboard players get dealt enchant"),
                "moved": [(e[0], [round(v, 3) for v in e[2]]) for e in a.entity_log[mark:] if e[0] == "set_entity_motion" and e[1] == a.entity_id],
                "thrown": said("data get entity @e[tag=it,limit=1] Pos[0] 1000")}))
        # ...of whom somebody hits who wears it
        clear()
        p.console(f"gamemode survival {b.name}")
        holds(b, "iron_chestplate" + ench("answers"), "armor.chest")
        holds(a, "stick")
        p.console(f"tp {b.name} {p.w(0, 0, 0)}")
        p.run(24)
        a.send_together(("attack", mc.varint(b.entity_id)), ("punch",))
        p.run(2)
        steps.append(("a chestplate that answers", {"a": said(f"data get entity {a.name} Health"), "b": said(f"data get entity {b.name} Health"),
                                                    "worn": said(f"data get entity {b.name} equipment.chest.components.minecraft:damage")}))
        # ...what somebody drops and is worth. (A husk: a zombie burns, and dies of that. A picks the points up.)
        for name in ("equipment_drops", "mob_experience", "keeps"):
            clear()
            p.console(f"gamemode survival {a.name}")
            p.console(f"experience set {a.name} 0 levels")
            p.console(f"experience set {a.name} 0 points")
            holds(a, "stick" + ench(name))
            # (What a mob wears makes it worth one to three points more, by a draw: where it is worth something it wears nothing.)
            p.console(f'summon husk {p.w(0, 0, 0)} {{NoAI:1b,Tags:["it"],Health:0.1f,DeathLootTable:"minecraft:empty"}}' if name == "mob_experience" else
                      f'summon husk {p.w(0, 0, 0)} {{NoAI:1b,Tags:["it"],Health:0.1f,DeathLootTable:"minecraft:empty",equipment:{{chest:{{id:"diamond_chestplate"'
                      + (f',components:{{enchantments:{{"{MINE}keeps":1}}}}' if name == "keeps" else "") + "}},drop_chances:{chest:"
                      + ("1.0f" if name == "keeps" else "0.001f") + "}}")
            p.run(24)
            strike()
            if name != "mob_experience":
                p.console(f"tp {a.name} {p.w(-6, 0, 0)}")       # (or it would now and then pick up what falls)
            p.run(25)
            steps.append((f"a husk dies of {name}", {"items": said("execute if entity @e[type=item]"),
                                                     "worth": [said(f"experience query {a.name} {what}") for what in ("levels", "points")] if name == "mob_experience" else []}))

        # A mace, from two blocks up.
        for name in ("plain", "smash"):
            clear()
            p.console(f"gamemode survival {a.name}")
            holds(a, "mace" + (ench(name) if name != "plain" else ""))
            pig()
            x, y, z = p.at(-2, 0, 0)
            a.send("move_player_pos", struct.pack(">dddB", x + 0.5, y + 2.5, z + 0.5, 0))
            p.run(1)
            a.send("move_player_pos", struct.pack(">dddB", x + 0.5, y + 0.5, z + 0.5, 0))
            strike()
            steps.append((f"a mace, {name}", about("Health")))
            a.send("move_player_pos", struct.pack(">dddB", x + 0.5, y, z + 0.5, 1))
            p.run(1)
        # What a block is worth, and a point to what is worn.
        clear()
        p.console(f"gamemode survival {a.name}")
        p.console(f"experience set {a.name} 0 levels")
        p.console(f"experience set {a.name} 0 points")
        p.console(f"setblock {p.w(0, 0, 0)} diamond_ore")
        holds(a, "diamond_pickaxe" + ench("block_experience"))
        for what in (0, 3):         # (START_DESTROY_BLOCK, STOP_DESTROY_BLOCK)
            a.send("player_action", mc.varint(what) + mc.pack_block_pos(*p.at(0, 0, 0)) + b"\x04" + mc.varint(3 + what))
            p.run(60)
        steps.append(("an ore is broken", {"gone": said(f"execute if block {p.w(0, 0, 0)} air"), "at least nine more than nothing":
                                           "pass" in said(f"execute if entity @a[name={a.name},level=1..]")}))
        clear()
        p.console(f"gamemode survival {a.name}")
        holds(a, "iron_sword" + ench("repair_with_xp", 1, ",damage=100"))
        p.console(f"summon experience_orb {p.w(-2, 0, 0)} {{Value:7}}")
        p.run(10)
        steps.append(("a sword is mended", {"worn": said(f"data get entity {a.name} SelectedItem.components.minecraft:damage")}))

    if "enchant_worn" in out:
        steps = out["enchant_worn"]
        for name, piece in (("damage_protection", "iron_chestplate"), ("damage_immunity", "iron_chestplate"), ("attributes", "iron_chestplate"), ("item_damage", "iron_chestplate")):
            clear()
            p.console(f"gamemode survival {b.name}")
            holds(b, piece + ench(name, 2), "armor.chest")
            facts = {"armor": said(f"attribute {b.name} minecraft:armor get"), "speed": said(f"attribute {b.name} minecraft:movement_speed get")}
            for type_ in ("generic", "mob_attack", "in_fire", MINE + "always", MINE + "never", MINE + "answer"):
                p.console(f"effect give {b.name} instant_health 1 5")
                p.run(24)
                facts[type_] = said(f"damage {b.name} 6 {type_}") + "; " + said(f"data get entity {b.name} Health")
            facts["worn"] = said(f"data get entity {b.name} equipment.chest.components.minecraft:damage")
            steps.append((f"{name} on {piece}", facts))
        clear()
        # what is worn and may not be taken off
        p.console(f"gamemode survival {a.name}")
        holds(a, "iron_helmet" + ench("keeps"), "armor.head")
        a.send("container_click", mc.varint(0) + mc.varint(a.state_id) + struct.pack(">hb", 5, 0) + mc.varint(1) + mc.varint(0) + b"\x00")
        p.run(2)
        steps.append(("a helmet that keeps where it is", {"head": said(f"data get entity {a.name} equipment.head.id")}))
        for type_ in (MINE + "always", MINE + "never", MINE + "answer"):     # the words of a death
            clear()
            p.console(f"gamemode survival {b.name}")
            mark = len(a.chat)
            p.console(f"damage {b.name} 1000 {type_} by {a.name}")
            p.run(3)
            steps.append((f"dies of {type_}", {"said": [m for m in a.said(mark) if "probe_enchant" in json.dumps(m)]}))
            b.send("client_command", mc.varint(0))
            p.run(4)
            b.send("player_loaded")
            p.run(24)

    if "enchant_shots" in out:
        steps = out["enchant_shots"]
        for name, bow, arrow in (("projectile_piercing", "bow", "arrow"), ("projectile_spawned", "bow", "arrow"), ("ammo_use", "bow", "arrow"), ("ammo_use", "bow", "tipped_arrow"),
                                 ("trident_return", "trident", ""), ("hit_block", "bow", "arrow"), ("item_damage", "bow", "arrow")):
            clear()
            p.console(f"gamemode survival {a.name}")
            p.console(f"setblock {p.w(4, 1, 0)} redstone_lamp" if name == "hit_block" else f"setblock {p.w(4, 1, 0)} stone")
            holds(a, bow + ench(name))
            if arrow:
                holds(a, f"{arrow} 5", "container.9")
            a.send("use_item", mc.varint(0) + mc.varint(1) + struct.pack(">ff", -90.0, 0.0))
            p.run(24)
            a.send("player_action", mc.varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + mc.varint(2))
            p.run(1)
            kind = "trident" if bow == "trident" else "arrow"
            facts = {"flies": {path: said(f"data get entity @e[type={kind},limit=1] {path}") for path in ("PierceLevel", "Fire", "Tags", "pickup")},
                     "left": said(f"execute if items entity {a.name} container.9 *"), "worn": said(f"data get entity {a.name} SelectedItem.components.minecraft:damage")}
            p.run(20)
            facts["block"] = [said(f"execute if block {p.w(4, 1, 0)} {what}") for what in ("stone", "redstone_lamp[lit=true]")]
            facts["over"] = said(f"execute if block {p.w(4, 2, 0)} gold_block")
            if bow == "trident":
                p.run(40)
                facts["back"] = said(f"execute if items entity {a.name} weapon.mainhand trident")
            steps.append((f"{name}, {bow} {arrow}", facts))
        clear()
        p.console(f"gamemode survival {a.name}")
        holds(a, "crossbow" + ench("projectile_count"))
        holds(a, "arrow 5", "container.9")
        a.send("use_item", mc.varint(0) + mc.varint(1) + struct.pack(">ff", -90.0, 0.0))
        p.run(26)
        a.send("player_action", mc.varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + mc.varint(2))
        p.run(2)
        loaded = said(f"data get entity {a.name} SelectedItem.components.minecraft:charged_projectiles")
        a.send("use_item", mc.varint(0) + mc.varint(2) + struct.pack(">ff", -90.0, 0.0))
        p.run(1)
        turned = sorted(e.faced[0] for e in of_type(b, "kArrow"))
        turned = [round((t - turned[2]) / 7) for t in turned]       # (each goes a little beside its way, by what is drawn)
        steps.append(("a crossbow for five", {"loaded": loaded, "turned": turned}))
        for level in (1, 2):
            clear()
            p.console(f"gamemode survival {a.name}")
            holds(a, "crossbow" + ench("crossbow", level))
            holds(a, "arrow 5", "container.9")
            mark = len(b.heard)
            a.send("use_item", mc.varint(0) + mc.varint(1) + struct.pack(">ff", -90.0, 0.0))
            p.run(8)
            steps.append((f"a crossbow loaded in a quarter of a second, {level}", {"heard": heard(b, mark), "loaded": said(f"data get entity {a.name} SelectedItem.components.minecraft:charged_projectiles")}))
        clear()
        p.console(f"gamemode survival {a.name}")
        p.console("weather rain")
        p.run(110)
        holds(a, "trident" + ench("trident_spin", 2))
        mark = len(b.heard) + len(b.entity_sounds)
        a.send("use_item", mc.varint(0) + mc.varint(1) + struct.pack(">ff", -90.0, 0.0))
        p.run(12)
        near = len(b.entity_sounds)
        a.send("player_action", mc.varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + mc.varint(2))
        p.run(1)
        steps.append(("a trident takes its holder along", {"flies": said("execute if entity @e[type=trident]"),
                                                           "heard": [(SOUNDS[s[0]] if isinstance(s[0], int) else str(s[0]), s[1]) for s in b.entity_sounds[near:]]}))
        p.console("weather clear")
        p.run(110)

    if "enchant_goes" in out:
        steps = out["enchant_goes"]
        for who, item, slot in ((a, "iron_boots" + ench("walks", 2), "armor.feet"), (a, "stick" + ench("ticks"), "weapon.offhand")):
            clear()
            p.console(f"gamemode survival {a.name}")
            p.console("scoreboard players reset * enchant")
            p.console(f"fill {p.w(2, -1, -1)} {p.w(3, -1, 1)} gold_block")
            holds(who, item, slot)
            most, walked = [], []

            def goes(x: int) -> None:
                """It says itself where it is and that it stands there: of one that is put somewhere the ground is not known until it has answered."""
                at = p.at(x, 0, 0)
                a.send("move_player_pos", struct.pack(">dddB", at[0] + 0.5, at[1], at[2] + 0.5, 1))
                p.run(3)
            for x in (-2, 2, 3, 5, 2, -2):
                goes(x)
                most.append(said(f"attribute {a.name} minecraft:max_health get"))
                walked.append(said("scoreboard players get walked enchant"))
            goes(2)
            p.console(f"item replace entity {a.name} {slot} with air")
            p.run(2)
            steps.append((f"{slot}, up and down", {"most": most, "walked": walked, "taken off": said(f"attribute {a.name} minecraft:max_health get"),
                                                   "ticked": "success" in said(f"scoreboard players get {a.name} enchant")}))
        clear()
        p.console("scoreboard players reset * enchant")
        p.console(f'summon pig {p.w(0, 0, 0)} {{{SOLID},Tags:["it"],equipment:{{feet:{{id:"stick",components:{{enchantments:{{"{MINE}ticks":1}}}}}}}}}}')
        p.run(1)
        for _ in range(2):          # (what wears it goes on with it though it stands still)
            before = said("scoreboard players get @e[tag=it,limit=1] enchant")
            p.run(200)
            steps.append(("a pig that ticks", {"counts": [before, said("scoreboard players get @e[tag=it,limit=1] enchant")]}))
        # a stone that is begun to be broken by hand
        clear()
        p.console(f"gamemode survival {a.name}")
        p.console(f"setblock {p.w(0, 0, 0)} redstone_lamp")
        p.console(f"setblock {p.w(0, 0, 1)} stone")
        holds(a, "stick" + ench("hit_block"))
        for dz in (0, 1):
            x, y, z = p.at(0, 0, dz)
            a.send("player_action", mc.varint(0) + mc.pack_block_pos(x, y, z) + b"\x04" + mc.varint(3 + dz * 2))
            p.run(1)
            a.send("player_action", mc.varint(2) + mc.pack_block_pos(x, y, z) + b"\x04" + mc.varint(4 + dz * 2))
            p.run(1)
        steps.append(("blocks that a stick begins to break", {"lamp": said(f"execute if block {p.w(0, 0, 0)} redstone_lamp[lit=true]"),
                                                              "over": said(f"execute if block {p.w(0, 1, 1)} gold_block")}))

    if "enchant_effects" in out:
        steps = out["enchant_effects"]
        for kind in KINDS:
            for level in (1, 2) if kind in ("apply_mob_effect", "ignite", "play_sound", "replace_disk") else (1,):
                clear()
                p.console("scoreboard players reset * enchant")
                p.console(f"gamemode survival {a.name}")
                p.console("team add probes")
                p.console(f"setblock {p.w(1, 0, 1)} oak_door[half=lower]")
                p.console(f"setblock {p.w(1, 1, 1)} oak_door[half=upper]")
                holds(a, "iron_sword" + ench("does_" + kind, level))
                pig()
                p.console("team join probes @e[tag=it]")
                before = tired()
                mark, seen, blasts = len(b.heard), len(b.particles), len(b.explosions)
                strike()
                facts = about("Health", "active_effects", "Fire", "Tags", "Pos[2] 1000")
                if kind == "apply_exhaustion":      # (four of them are a point of its food)
                    facts["tired"] = (tired() - before) % 400
                facts["worn"] = said(f"data get entity {a.name} SelectedItem.components.minecraft:damage")
                facts["heard"] = [s for s in heard(b, mark) if not any(w in str(s[0]) for w in ("Attack", "Pig", "Generic", "Ambient", ":ambient"))]    # (a pack's cow lows too)
                facts["particles"] = [str(v) for v in b.particles[seen:]] if kind == "spawn_particles" else []
                # (How far a blast's rays go is drawn: of the blocks only the one beneath it is sure.)
                where = ((0, -1, 0),) if kind == "explode" else ((0, -1, 0), (1, -1, 0), (2, -1, 0), (0, -2, 0), (0, -1, 2), (0, 0, 2))
                facts["blocks"] = {what: [at for at in where if said(f"execute if block {p.w(*at)} {what}").endswith("pass")]
                                   for what in ("gold_block", "glass", "grass_block[snowy=true]", "air")}
                facts["door"] = said(f"execute if block {p.w(1, 0, 1)} oak_door[open=true]")
                facts["there"] = [said(f"execute if entity @e[type={t}]") for t in ("cow", "lightning_bolt")]
                facts["team"] = said("team list probes")
                facts["struck"] = said("scoreboard players get struck enchant")
                facts["blast"] = [{k: v for k, v in e.items() if k in ("radius", "particle", "options", "sound", "block_particles", "play_sound")}
                                  | {"center": [round(v - w, 3) for v, w in zip(e["center"], p.at(0, 0, 0))]} for e in b.explosions[blasts:]]
                steps.append((f"{kind} {level}", facts))
                p.console("team remove probes")
    clear()
    p.console("scoreboard objectives remove enchant")
    p.console("gamerule natural_health_regeneration true")
    p.console(f"gamemode creative {a.name}")
    p.console(f"gamemode creative {b.name}")
    return out
