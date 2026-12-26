# SPDX-License-Identifier: GPL-3.0-or-later
"""The game rules players, portals and chunks go by (src/server/game_rules.hpp): what is said and who is told as each is set, what it
changes - and what every command comes to, which `execute store` writes into a score (part rules_results: it wants `/execute store`).
`compare.py records_probe -k rules_told`, ...

What is drawn is no step: where somebody appears is asked where one column alone has room, or by how far from the spawn it is."""
import struct

import mcproto as mc

PARTS = {"rules_told", "rules_hurt", "rules_death", "rules_appear", "rules_nether", "rules_watch", "rules_results"}

MADE = {"advance_time": "true", "allow_entering_nether_using_portals": "true", "drowning_damage": "true", "ender_pearls_vanish_on_death": "true",
        "fall_damage": "true", "fire_damage": "true", "freeze_damage": "true", "global_sound_events": "true", "immediate_respawn": "false",
        "keep_inventory": "false", "lava_source_conversion": "false", "max_block_modifications": "32768", "max_command_forks": "65536",
        "players_nether_portal_creative_delay": "0", "players_nether_portal_default_delay": "80", "reduced_debug_info": "false",
        "respawn_radius": "0", "spectators_generate_chunks": "true", "spread_vines": "true", "water_source_conversion": "true"}


def record(p) -> dict:
    out: dict[str, list] = {part: p.steps(part) for part in PARTS}
    a, b = p.a, p.b
    x, y, z = p.at(0, 0, 0)

    def wants(part: str) -> bool:
        return not p.only or part in p.only

    def rule(name: str, value) -> None:
        p.console(f"gamerule minecraft:{name} {value}")

    def lives(client) -> None:
        """It asks to come back, and is loaded: nothing hurts it before."""
        client.send("client_command", mc.varint(0))
        for _ in range(6):
            p.sync()
        client.send("player_loaded")
        p.run(3)

    def stands(client, where: tuple) -> None:
        p.console(f"tp {client.name} {where[0]} {where[1]} {where[2]}")
        p.sync()
        client.send("move_player_pos", struct.pack(">dddB", *client.pos, 1))
        p.sync()

    def told_of_rules(client, since: int, events: int) -> dict:
        """The game events, and the entity events of its own player; the clocks' rates, where it was told of all."""
        return {"game events": [data for name, data in client.log[since:] if name == "game_event"],
                "entity events": [what for name, eid, what in client.entity_log[events:] if name == "entity_event" and eid == client.entity_id]}

    # ---------------------------------------------------------------- what is said of each, and who is told
    if wants("rules_told"):
        steps = out["rules_told"]
        for name, made in MADE.items():
            other = {"true": "false", "false": "true"}.get(made) or "7"
            said = [p.said(a, f"gamerule {name}"), p.said(a, f"gamerule {name} {made}")]
            mark, events, clocks = len(b.log), len(b.entity_log), len(b.time_log)
            said.append(p.said(a, f"gamerule minecraft:{name} {other}"))
            p.sync()
            facts = {"said": said, **told_of_rules(b, mark, events)}
            if name == "advance_time":
                facts["clocks"] = [sorted((clock, state[2]) for clock, state in told.items()) for _, told in b.time_log[clocks:] if told]
            mark, events = len(b.log), len(b.entity_log)
            said.append(p.said(a, f"gamerule minecraft:{name} {made}"))
            p.sync()
            facts["back"] = told_of_rules(b, mark, events)
            steps.append((name, facts))
        for line in ("gamerule respawn_radius -1", "gamerule max_block_modifications 0", "gamerule max_command_forks -1",
                     "gamerule players_nether_portal_default_delay -1", "gamerule keep_inventory 1", "gamerule keepInventory"):
            steps.append((line, {"said": p.said(a, line)}))
        rule("max_block_modifications", 9)
        steps.append(("as many as it says", {"said": p.said(a, f"fill {p.w(4, 0, 4)} {p.w(6, 0, 6)} stone")}))
        steps.append(("one more", {"said": p.said(a, f"fill {p.w(4, 1, 4)} {p.w(8, 1, 5)} stone")}))
        rule("max_block_modifications", 32768)
        p.console(f"fill {p.w(4, 0, 4)} {p.w(6, 0, 6)} air")

    # ---------------------------------------------------------------- what hurts a player
    if wants("rules_hurt"):
        steps = out["rules_hurt"]
        p.console("difficulty normal")
        rule("natural_health_regeneration", "false")
        p.console(f"gamemode survival {b.name}")
        kinds = {"drowning_damage": ("drown",), "fall_damage": ("fall", "stalagmite", "ender_pearl"),
                 "fire_damage": ("in_fire", "on_fire", "lava", "hot_floor", "campfire"), "freeze_damage": ("freeze",)}
        for off in kinds:
            rule(off, "false")
            facts = {}
            for kind in [k for of in kinds.values() for k in of] + ["cactus"]:
                was = b.health
                said = p.said(a, f"damage {b.name} 1 minecraft:{kind}")
                p.run(12)
                facts[kind] = {"said": said, "lost": round(was - b.health, 4)}
                p.console(f"effect give {b.name} minecraft:instant_health 1 4")
                p.run(1)
            steps.append((off, facts))
            rule(off, "true")
        rule("natural_health_regeneration", "true")

    # ---------------------------------------------------------------- who dies, and comes back
    if wants("rules_death"):
        steps = out["rules_death"]
        rule("show_advancement_messages", "false")
        p.console(f"gamemode survival {b.name}")
        stands(a, (x + 0.5, y, z + 20.5))
        for name, dies_with, comes_with in (("as it is made", "false", "false"), ("kept", "true", "true"), ("said while it lies there", "false", "true"),
                                            ("...and taken back", "true", "false")):
            stands(b, (x + 4.5, y, z + 0.5))
            for line in (f"clear {b.name}", f"give {b.name} dirt 3", f'give {b.name} diamond_sword[enchantments={{"minecraft:vanishing_curse":1}}]',
                         f"item replace entity {b.name} armor.chest with diamond_chestplate", f"experience set {b.name} 7 levels",
                         f"experience set {b.name} 5 points"):
                p.console(line)
            p.run(2)
            rule("keep_inventory", dies_with)
            before = set(a.entities)
            p.console(f"kill {b.name}")
            p.run(1)
            fell = sorted({e.type for eid, e in a.entities.items() if eid not in before})     # (into how many orbs is drawn)
            p.console("kill @e[type=!player]")
            p.run(22)
            rule("keep_inventory", comes_with)
            mark = len(b.menu_log)
            lives(b)
            steps.append((name, {"fell": fell, "carries": [s and list(s[:2]) for s in b.slots], "xp": list(b.xp), "sent": [m[0] for m in b.menu_log[mark:]],
                                 "armor": p.said(a, f"attribute {b.name} minecraft:armor get")}))
        rule("keep_inventory", "false")
        p.console(f"clear {b.name}")
        p.console(f"experience set {b.name} 0 levels")
        rule("show_advancement_messages", "true")

    # ---------------------------------------------------------------- where who has no place of their own appears
    if wants("rules_appear"):
        steps = out["rules_appear"]
        was = mc.Reader(bytes.fromhex(next(data for name, data in reversed(a.log) if name == "set_default_spawn_position")))
        was.str()
        bx, by, bz = mc.unpack_block_pos(was.u64())
        sx, sz = x + 12, z
        p.console(f"setworldspawn {sx} {y} {sz} 90 0")

        def dies() -> list:
            p.console(f"kill {b.name}")
            p.run(2)
            lives(b)
            return [b.pos[0] - sx, b.pos[1] - y, b.pos[2] - sz]
        rule("respawn_radius", 1)
        p.console(f"fill {sx - 1} {y} {sz - 1} {sx + 1} {y} {sz + 1} stone_slab")
        p.console(f"setblock {sx + 1} {y} {sz - 1} air")
        steps.append(("one column of nine has room", {"at": [dies() for _ in range(3)]}))
        p.console(f"setblock {sx + 1} {y} {sz - 1} stone_slab")
        steps.append(("none has", {"at": dies()}))
        p.console(f"fill {sx - 1} {y} {sz - 1} {sx + 1} {y} {sz + 1} air")
        steps.append(("all have", {"within": [max(abs(d - 0.5) for d in at[::2]) <= 1 and at[1] == 0 for at in (dies() for _ in range(4))]}))
        rule("respawn_radius", 0)
        steps.append(("no radius", {"at": dies()}))
        p.console(f"setworldspawn {bx} {by} {bz} 0 0")

    # ---------------------------------------------------------------- a portal nobody may go through, and how long one has to stand in it
    if wants("rules_nether"):
        steps = out["rules_nether"]
        frame = (16, 0, 6)      # (of three by three: along x)
        p.console(f"fill {p.w(16, -1, 6)} {p.w(19, 3, 6)} obsidian")
        p.console(f"fill {p.w(17, 0, 6)} {p.w(18, 2, 6)} air")
        p.console(f"setblock {p.w(17, 0, 6)} fire")
        inside, beside = (x + frame[0] + 2.0, y, z + 6.5), (x + frame[0] + 2.0, y, z + 9.5)

        def goes(ticks: int) -> dict:
            """B steps into it: whether it is in another dimension so many ticks later. (Its own ticks go on in a game that stands.)"""
            before = len(b.respawns)
            stands(b, inside)
            for _ in range(ticks):
                p.sync()
            for _ in range(12):
                p.run(1)
            went = [r["dimension"] for r in b.respawns[before:]]
            if went:
                b.send("player_loaded")
                p.console(f"execute in minecraft:overworld run tp {b.name} {beside[0]} {beside[1]} {beside[2]}")
                for _ in range(8):
                    p.sync()
                b.send("player_loaded")
            stands(b, beside)
            for _ in range(14):
                p.sync()
            return {"went": went}
        p.console(f"gamemode creative {b.name}")
        rule("allow_entering_nether_using_portals", "false")
        steps.append(("nobody may", goes(10)))
        rule("allow_entering_nether_using_portals", "true")
        steps.append(("a creative player", goes(10)))
        rule("players_nether_portal_creative_delay", 1000)
        steps.append(("a creative player that has to wait", goes(10)))
        rule("players_nether_portal_creative_delay", 0)
        p.console(f"gamemode survival {b.name}")
        rule("players_nether_portal_default_delay", 1000)
        steps.append(("a survivor that has to wait", goes(10)))
        rule("players_nether_portal_default_delay", 0)
        steps.append(("a survivor that has not", goes(10)))
        rule("players_nether_portal_default_delay", 80)
        p.console(f"gamemode creative {b.name}")
        p.console(f"fill {p.w(16, -1, 6)} {p.w(19, -1, 6)} grass_block")
        p.console(f"fill {p.w(16, 0, 6)} {p.w(19, 3, 6)} air")

    # ---------------------------------------------------------------- who watches where nobody is
    if wants("rules_watch"):
        steps = out["rules_watch"]
        far = 4000 + (x & 1023)
        p.console(f"gamemode spectator {b.name}")
        rule("spectators_generate_chunks", "false")

        def looks(px: int) -> dict:
            p.console(f"tp {b.name} {px}.5 80 0.5")
            for _ in range(60):
                p.sync()
            return {"center": b.chunk_center == (px >> 4, 0), "chunks": bool(b.chunks)}
        steps.append(("off", looks(far)))
        rule("spectators_generate_chunks", "true")
        steps.append(("on", looks(far + 1000)))
        p.console(f"gamemode creative {b.name}")
        stands(b, (x - 1.5, y, z + 0.5))

    # ---------------------------------------------------------------- what a command comes to
    if wants("rules_results"):
        steps = out["rules_results"]
        name = b.name
        for line in ("scoreboard objectives add result dummy", "scoreboard objectives add success dummy", "scoreboard objectives add tr trigger",
                     "gamerule minecraft:advance_time false", f"summon armor_stand {p.w(6, 0, 0)} {{Tags:[\"r\"],Invulnerable:1b}}",
                     f"summon pig {p.w(6, 0, 3)} {{Tags:[\"q\"],attributes:[{{id:\"minecraft:movement_speed\",base:0d}}]}}",
                     f"setblock {p.w(8, 0, 0)} chest", f"clear {name}", f"experience set {name} 0 levels", f"scoreboard players enable {a.name} tr"):
            p.console(line)
        here = p.w(9, 0, 9)
        lines = [
            f"advancement grant {name} only minecraft:story/mine_stone", f"advancement grant {name} only minecraft:story/mine_stone",
            f"advancement grant {name} until minecraft:story/smelt_iron", f"advancement revoke {name} everything",
            "attribute @e[tag=q,limit=1] minecraft:max_health get", "attribute @e[tag=q,limit=1] minecraft:max_health get 2.55",
            "attribute @e[tag=q,limit=1] minecraft:max_health base set 12.5", "attribute @e[tag=q,limit=1] minecraft:max_health base get 10",
            "attribute @e[tag=q,limit=1] minecraft:max_health base reset",
            "attribute @e[tag=q,limit=1] minecraft:max_health modifier add a:b 3.7 add_value",
            "attribute @e[tag=q,limit=1] minecraft:max_health modifier add a:b 3.7 add_value",
            "attribute @e[tag=q,limit=1] minecraft:max_health modifier value get a:b 10",
            "attribute @e[tag=q,limit=1] minecraft:max_health modifier remove a:b",
            'bossbar add r:one "One"', 'bossbar add r:one "One"', 'bossbar add r:two "Two"', "bossbar list", "bossbar set r:one value 7",
            "bossbar set r:one value 7", "bossbar set r:one max 55", "bossbar set r:one color red", "bossbar set r:one style notched_6",
            'bossbar set r:one name "Eins"', "bossbar set r:one visible false", "bossbar get r:one visible", "bossbar set r:one visible true",
            "bossbar get r:one visible", "bossbar get r:one value", "bossbar get r:one max", f"bossbar set r:one players {name}",
            "bossbar get r:one players", "bossbar set r:one players", "bossbar remove r:two", "bossbar remove r:one",
            f"give {name} dirt 70", f"give {name} stone 3", f"clear {name} dirt 0", f"clear {name} dirt 5", f"clear {name} gold_ingot",
            f"clear {name}", f"clear {name}",
            "data get entity @e[tag=q,limit=1]", "data get entity @e[tag=q,limit=1] Health", "data get entity @e[tag=q,limit=1] Health 2.5",
            "data get entity @e[tag=q,limit=1] Pos", "data get entity @e[tag=q,limit=1] Tags[0]", "data get entity @e[tag=q,limit=1] nothing",
            "damage @e[tag=q,limit=1] 1", "damage @e[tag=r,limit=1] 1", "defaultgamemode survival", "defaultgamemode creative",
            "difficulty", "difficulty hard", "difficulty hard", "difficulty normal",
            "effect give @e[tag=q] minecraft:speed 10 1", "effect give @e[tag=q] minecraft:speed 10 0", "effect clear @e[tag=q] minecraft:haste",
            "effect clear @e[tag=q] minecraft:speed", "effect clear @e[tag=q]", "effect give @e[tag=r] minecraft:speed",
            f"experience add {name} 3 levels", f"experience add {name} 5", f"experience query {name} levels", f"experience query {name} points",
            f"experience set {name} 500 points", f"experience set {name} 0 levels",
            f"fill {here} {p.w(11, 1, 11)} stone", f"fill {here} {p.w(11, 1, 11)} stone", f"fill {here} {p.w(11, 1, 11)} air destroy",
            f"fill {here} {p.w(11, 2, 11)} glass hollow", f"fill {here} {p.w(11, 2, 11)} stone outline",
            f"fill {here} {p.w(11, 2, 11)} dirt replace glass", f"fill {here} {p.w(11, 2, 11)} dirt keep",
            f"fill {here} {p.w(11, 2, 11)} air strict",
            f"gamemode survival {name}", f"gamemode survival {name}", f"gamemode creative {name}",
            "gamerule keep_inventory", "gamerule keep_inventory true", "gamerule keep_inventory true", "gamerule keep_inventory false",
            "gamerule max_entity_cramming", "gamerule max_entity_cramming 30", "gamerule max_entity_cramming 24",
            "help give", "help nothing",
            f"item replace block {p.w(8, 0, 0)} container.0 with dirt 5", f"item replace entity {name} hotbar.0 with stone",
            f"item replace entity {name} hotbar.1 from block {p.w(8, 0, 0)} container.0", f"item replace block {p.w(8, 0, 0)} container.99 with dirt",
            f"clear {name}", "kill @e[tag=nobody]", "list", "list uuids",
            "me waves", "say hello", f"msg {name} hello", "teammsg hello",
            f"playsound minecraft:entity.pig.ambient master {name}", f"playsound minecraft:entity.pig.ambient master {name} ~ ~900 ~",
            f"stopsound {name}", f"recipe take {name} *", f"recipe give {name} minecraft:stick", f"recipe give {name} minecraft:stick",
            f"recipe take {name} minecraft:stick",
            "ride @e[tag=q,limit=1] mount @e[tag=r,limit=1]", "ride @e[tag=q,limit=1] dismount", "ride @e[tag=q,limit=1] dismount",
            "rotate @e[tag=q,limit=1] 30 10", "rotate @e[tag=q,limit=1] facing ~ ~ ~",
            "scoreboard objectives add o dummy", "scoreboard objectives add o dummy", "scoreboard objectives list", "scoreboard objectives setdisplay list o",
            "scoreboard objectives setdisplay list o", "scoreboard objectives setdisplay list", "scoreboard objectives modify o rendertype hearts",
            'scoreboard objectives modify o displayname "O"', "scoreboard players set x o 5", "scoreboard players set y o -3",
            "scoreboard players set z o 0", "scoreboard players add x o 2147483647", "scoreboard players remove y o 4", "scoreboard players get y o",
            "scoreboard players get nobody o", "scoreboard players operation x o += y o", "scoreboard players list", "scoreboard players list x",
            "scoreboard players enable x o", "scoreboard players enable x tr", "scoreboard players enable x tr", "scoreboard players reset x o",
            "scoreboard players reset x", "trigger tr", "trigger tr", "scoreboard objectives remove o",
            f"setblock {here} stone", f"setblock {here} stone", f"setblock {here} dirt keep", f"setblock {here} air destroy",
            f"spawnpoint {name}", "spectate", "summon minecraft:pig ~ ~ ~8 {Tags:[\"s\"]}", "kill @e[tag=s]",
            "team add t", "team add t", "team add u", "team list", f"team join t {name} x y", "team list t", "team modify t color red",
            "team modify t color red", 'team modify t prefix "p"', "team modify t friendlyFire false", f"team leave {name}", "team empty t", "team empty t",
            "team remove t", "team remove u",
            f"tp {name} {p.w(-2, 0, 0)}", f'tellraw {name} "x"', "tick query", "tick rate 20",
            "time set 1000", "time set 1000", "time add 500", "time query time", "time query minecraft:day", "time query minecraft:day repetition",
            "time set minecraft:noon", "time pause", "time pause", "time resume", "time rate 2", "time rate 1",
            "version", "weather rain 100", "weather thunder", "weather clear",
            "worldborder get", "worldborder set 5000.5", "worldborder add -0.7", "worldborder set 59999968", "worldborder center 3 3", "worldborder center 0 0",
            "worldborder damage amount 1.7", "worldborder damage amount 0.2", "worldborder damage buffer 7.9", "worldborder damage buffer 5",
            "worldborder warning distance 9", "worldborder warning distance 5", "worldborder warning time 400", "worldborder warning time 300",
            f"setblock {p.w(8, 0, 4)} bell", "locate poi minecraft:meeting", "locate poi minecraft:lodestone",
            "pardon-ip 1.2.3.4", "pardon-ip nothing", f"deop {name}", f"op {name}", f"op {name}", f"deop {name}",
            "setidletimeout 0",
        ]
        asked: dict[str, int] = {}
        for line in lines:
            for who in ("result", "success"):
                p.console(f"scoreboard players set it {who} -77")
            a.send("chat_command", mc.mc_str(f"execute store result score it result store success score it success run {line}"))
            for _ in range(4):
                p.sync()
            asked[line] = asked.get(line, 0) + 1
            step = line.replace(a.name, "A").replace(name, "B") + (f" ({asked[line]})" if asked[line] > 1 else "")
            steps.append((step, {who: p.said(a, f"scoreboard players get it {who}") for who in ("result", "success")}))
        for line in ("gamerule minecraft:advance_time true", "kill @e[type=!player]", f"setblock {p.w(8, 0, 0)} air", f"setblock {p.w(8, 0, 4)} air",
                     f"clear {name}", f"op {a.name}"):
            p.console(line)
    return {part: rows for part, rows in out.items() if rows}
