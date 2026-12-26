# SPDX-License-Identifier: GPL-3.0-or-later
"""The world border (docs/conventions/world-border.md): every way of writing /worldborder and who is told what of it, what flies, falls
and lies about its lines, what it does to who is outside, which blocks work there and what a player's hands may do, and where the dead
come back when it leaves the world's spawn out. `compare.py records_probe -k border`."""
import json
import struct

import mcproto as mc

PARTS = {"border_command", "border_moves", "border_rest", "border_hurts", "border_blocks", "border_hands", "border_shots", "border_portal", "border_spawn"}

STAYS = 'attributes:[{id:"minecraft:movement_speed",base:0d}]'
NEW = ("damage amount 0.2", "damage buffer 5", "warning distance 5", "warning time 300", "center 0 0", "set 59999968")   # as it is made
EAST, UP = 5, 1


def record(p) -> dict:
    out: dict[str, list] = {part: p.steps(part) for part in PARTS}
    a, b = p.a, p.b

    def wants(part: str) -> bool:
        return not p.only or part in p.only

    def middle(dx: float, dz: float = 0.0) -> str:
        """The middle of a block of the place's floor (or so far beside it)."""
        x, y, z = p.at(0, 0, 0)
        return f"{x + dx + 0.5} {y} {z + dz + 0.5}"

    def border(line: str) -> None:
        p.console(f"execute in minecraft:overworld run worldborder {line}")

    def about(size: float, dx: float = 0.0, dz: float = 0.0) -> None:
        """The border is there at once, its middle so far from where this module's place begins."""
        x, _, z = p.at(0, 0, 0)
        border(f"center {x + dx} {z + dz}")
        border(f"set {size}")

    def as_made() -> None:
        for line in NEW:
            border(line)

    def asked(selector: str, path: str) -> str:
        said = p.said(a, f"data get entity {selector} {path}")
        return json.dumps(said[0].get("with", said)[-1]) if said and isinstance(said[0], dict) and "with" in said[0] else json.dumps(said)

    def asked_all(queries: list) -> list:
        """asked(), of many (selector, path) at once: sent together, answered in their order."""
        mark = len(a.chat)
        for selector, path in queries:
            a.send("chat_command", mc.mc_str(f"data get entity {selector} {path}"))
        said: list = []
        for _ in range(40):         # (vanilla has them wait for each other: they are not all behind the next ping)
            p.sync()
            said = [m for m in a.said(mark) if m.get("translate") != "chat.type.admin"]
            if len(said) >= len(queries):
                break
        assert len(said) == len(queries), (len(said), len(queries))
        return [json.dumps(m["with"][-1]) if m.get("translate") == "commands.data.entity.query" else json.dumps(m) for m in said]

    def lines(*all_of_them: str) -> None:
        """Lines of the console, carried out by the time this returns."""
        for line in all_of_them:
            p.lock.console(line)
        p.console("scoreboard players list")

    def clear() -> None:
        p.console("kill @e[type=!player]")
        p.run(22)

    def put(at: tuple, block: str) -> None:
        p.console(f"setblock {p.w(*at)} {block}")

    told_of: dict = {}
    read = [0]

    def block(at: tuple):
        """The state A is shown there: what it was last told of (the client's own model takes no word of a block here: it ends no ticks),
        else its chunk's."""
        for name, data in a.log[read[0]:]:
            if name == "block_update":
                pos, state = mc.parse_block_update(mc.Reader(bytes.fromhex(data)))
                told_of[pos] = state
            elif name == "section_blocks_update":
                told_of.update(mc.parse_section_blocks_update(mc.Reader(bytes.fromhex(data))))
        read[0] = len(a.log)
        pos = p.at(*at)
        return told_of[pos] if pos in told_of else a.block_at(pos)

    def stands(where: str) -> None:
        """B is put there and, as a client does, says that it stands: who only hangs about is put out for flying."""
        p.console(f"tp {b.name} {where}")
        p.sync()
        b.send("move_player_pos", struct.pack(">dddB", *b.pos, 1))

    # ---------------------------------------------------------------- what it is told, and what it says
    if wants("border_command"):
        steps = out["border_command"]
        steps.append(("as it is told to who joins", {"border": dict(a.border), "log": a.border_log[:1]}))

        def played(client, *lines: str) -> None:
            for line in lines:
                mark = len(b.border_log)
                said = p.said(client, line)
                name, names = line, {name for name, _ in steps}
                while name in names:
                    name += " (again)"
                steps.append((name, {"said": said, "sent": b.border_log[mark:]}))
        w = "worldborder "
        x, _, z = p.at(0, 0, 0)
        played(a, w + "get", w + f"center {x} {z}", w + f"center {x} {z}", w + f"center {x}.0 {z}.0", w + "center ~ ~", w + "center ~1.5 ~-2.25", w + "center ~",
               w + "center", w + "center ^ ^", w + "center 1", w + "center 1 ^", w + "center 30000000 0", w + "center 0 -29999985", w + "center 29999984 0",
               w + "center 1.1 -7.77", w + "center a b", w + f"center {x} {z}", w + "set 59999968", w + "set 59999969", w + "set 100", w + "set 100", w + "get",
               w + "set 0.5", w + "set 0.99999", w + "set -3", w + "set 1", w + "set 100.25", w + "set 1000 10s", w + "get", w + "set 500 5",
               w + "get", w + "set 500 100", w + "set 250 0", w + "set 250 1d", w + "set 250.5 -1", w + "set 300 1x", w + "set", w + "set abc")
        p.run(3)
        played(a, w + "get", w + "add 10 40t", w + "add 10", w + "get", w + "add 0", w + "add -7.5", w + "add -7.5 2s", w + "add -1000", w + "add 59999968",
               w + "add 1 0", w + "add", w + "get")
        p.run(50)
        played(a, w + "get", w + "damage amount 0.2", w + "damage amount 1.5", w + "damage amount 1.5", w + "damage amount 0", w + "damage amount -1",
               w + "damage amount 3000000000", w + "damage buffer 5", w + "damage buffer 2.505", w + "damage buffer 0", w + "damage buffer -0.1", w + "damage",
               w + "damage amount", w + "warning distance 5", w + "warning distance 12", w + "warning distance -1", w + "warning distance 1.5", w + "warning time 300",
               w + "warning time 15s", w + "warning time 7", w + "warning time -1", w + "warning", w, "worldborder")
        played(b, w + "get", w + "set 10")
        played(a, "execute in minecraft:the_nether run worldborder get", "execute in minecraft:the_nether run worldborder set 5000",
               "execute in minecraft:the_nether run worldborder get", w + "get", "execute in minecraft:the_nether run worldborder set 59999968",
               "execute in minecraft:the_end run worldborder warning time 9", "execute in minecraft:the_end run worldborder warning time 300")
        steps.append(("as the client has it by then", {"border": dict(b.border)}))
        # One that moves, as its size is asked tick by tick, and as one that joins is told of it.
        border("set 200")
        border("set 190 8")
        for tick in range(10):
            played(a, w + "get")
            p.run(1)
        border("set 400 4000")
        p.run(5)
        third = p.third("C")
        steps.append(("one that joins while it moves", {"log": third.border_log}))
        p.gone(third)
        as_made()

    # ---------------------------------------------------------------- what moves
    if wants("border_moves"):
        steps = out["border_moves"]
        p.console("gamerule minecraft:mob_griefing false")      # (a skull's hole in the ground would be in everybody's way)
        things = {
            "an item": 'item {Item:{id:"minecraft:stone",count:1},PickupDelay:32767s,',
            "an arrow": "arrow {", "a trident": 'trident {item:{id:"minecraft:trident",count:1},', "a snowball": "snowball {", "an egg": "egg {",
            "TNT": "tnt {fuse:200s,", "sand": 'falling_block {BlockState:{Name:"minecraft:sand"},Time:1,', "a cart": "minecart {", "a boat": "oak_boat {",
            "an armor stand": "armor_stand {", "a pig": f"pig {{{STAYS},", "experience": "experience_orb {Value:3s,", "a rocket": "firework_rocket {LifeTime:60,",
            "a fireball": "small_fireball {", "a wither skull": "wither_skull {", "a llama's spit": "llama_spit {", "a wind charge": "wind_charge {"}
        # (x, y, z, the motion, whether they may all go at once, three blocks from each other along the line.)
        ways = {"east": (7.5, 1.0, 0.5, (0.9, 0.1, 0.05), True), "from outside": (10.4, 0.5, 0.5, (-0.6, 0.1, 0.0), True),
                "further out": (9.6, 0.5, 0.5, (0.5, 0.1, 0.0), True), "down beside it": (9.69, 1.0, 0.5, (0.05, -0.3, 0.0), True),
                "at the corner": (7.9, 0.5, 8.1, (0.7, 0.2, 0.6), False), "from outside, past the corner": (10.45, 0.5, 10.45, (-0.5, 0.1, -0.1), False)}
        for size in (60.0, 59.0):
            for way, (x, y, z, motion, together) in ways.items():
                if size == 59.0 and way not in ("east", "at the corner"):
                    continue
                # (The lines are ten blocks from the place's middle: the border is wide, and its middle is elsewhere.)
                about(size, -20.0, 0.0 if together else -20.0)
                for group in ([list(things)] if together else [[name] for name in things]):
                    at = p.at(0, 0, 0)
                    lines(*(f"summon {things[name].split(' {')[0]} {at[0] + x} {at[1] + y} {at[2] + z + (3 * i - 24 if together else 0)} "
                            f"{{Tags:[t{i}],Motion:[{motion[0]}d,{motion[1]}d,{motion[2]}d],{things[name].split(' {', 1)[1]}}}".replace(",}", "}")
                            for i, name in enumerate(group)))
                    path = []
                    for ticks in (1, 1, 1, 2, 4, 8) if together else (2, 2, 8):
                        p.run(ticks)
                        got = asked_all([(f"@e[tag=t{i},limit=1]", what) for i in range(len(group)) for what in ("Pos", "Motion")])
                        path.append([got[2 * i:2 * i + 2] for i in range(len(group))])
                    for i, name in enumerate(group):
                        if name == "an item" and "outside" in way:
                            continue        # (it is in the wall: where to it is pushed is a draw)
                        # (...and one that lies there goes on every fourth tick, by its number.)
                        steps.append((f"{name}, {way}, {size}", {f"after {n}": row[i] if name != "an item" else row[i][0] for n, row in enumerate(path)
                                                                 if name != "an item" or n < 5}))
                    x0, _, z0 = at      # (the fire of a fireball, a block of sand)
                    lines("kill @e[type=!player]", f"fill {x0 + 4} -60 {z0 - 26} {x0 + 16} -56 {z0 + 28} air")
                    p.run(21 if together or things[group[0]].startswith(("armor", "pig")) else 1)
        clear()
        p.console("gamerule minecraft:mob_griefing true")
        # A lead's knot and a frame are no movers. A player is where its client says: no wall holds it, or puts it back.
        about(20.0)
        p.console(f"tp {b.name} {middle(9)}")
        p.run(2)
        before = len(b.log)
        x, y, z = b.pos
        for step in (0.3, 0.3, 0.3, 0.3):
            x += step
            b.send("move_player_pos", struct.pack(">dddB", x, y, z, 1))
            p.run(1)
        steps.append(("a client that goes through it", {"where": asked(b.name, "Pos"), "put back": sum(n == "player_position" for n, _ in b.log[before:])}))
        p.console(f"tp {b.name} {p.w(-2, 0, 0)}")
        as_made()

    # ---------------------------------------------------------------- what lies there as it comes
    if wants("border_rest"):
        steps = out["border_rest"]
        about(24.0)
        rest = {"an armor stand": "armor_stand {", "a pig": f"pig {{{STAYS},", "a cart": "minecart {", "a boat": "oak_boat {",
                "experience": "experience_orb {Value:3s,", "TNT": "tnt {fuse:2000s,"}
        for i, (name, tag) in enumerate(rest.items()):
            kind, more = tag.split(" {", 1)
            x, y, z = p.at(9, 0, 0)
            p.console(f"summon {kind} {x + 0.5} {y} {z - 9 + 3 * i} {{Tags:[t],Rotation:[0f,0f],{more}}}".replace(",}", "}"))
        p.run(60)

        def there() -> dict:
            return dict(zip(rest, asked_all([(f"@e[tag=t,type={tag.split(' {')[0]},limit=1]", "Pos") for tag in rest.values()])))
        steps.append(("they lie within it", there()))
        border("set 18 12")
        for tick in range(16):
            p.run(1)
            steps.append((f"it comes in, tick {tick}", there()))
        border("set 24 6")
        for tick in range(8):
            p.run(1)
            steps.append((f"it goes, tick {tick}", there()))
        clear()
        # An item in its wall is in nobody's hands: it falls through the ground (noPhysics), pushed to where there is room - by a draw.
        x, y, z = p.at(9, 0, 0)
        p.console(f'summon item {x + 0.5} {y} {z + 0.5} {{Tags:[t],PickupDelay:32767s,Item:{{id:"minecraft:stone",count:1}}}}')
        p.run(60)
        border("set 18")
        where = asked("@e[tag=t,limit=1]", "Pos")
        p.run(3)
        steps.append(("an item it has come over", {"lies where it lay": asked("@e[tag=t,limit=1]", "Pos") == where}))
        clear()
        # Whom it leaves out asks for its way as any other: a thing outside at rest, a mob that would walk in.
        about(20.0)
        for name, dx in (("inside", 9.4), ("on the line", 9.9), ("outside", 10.6), ("far outside", 13.5)):
            for push in (0.3, -0.3):
                p.console(f"summon armor_stand {x - 9 + dx} {y} {z + 0.5} {{Tags:[t],Motion:[{push}d,0.2d,0d]}}")
                p.run(12)
                steps.append((f"{name}, pushed by {push}", {"where": asked("@e[tag=t,limit=1]", "Pos")}))
                clear()
        as_made()

    # ---------------------------------------------------------------- who is outside
    if wants("border_hurts"):
        steps = out["border_hurts"]
        def loses(dx: float) -> list:
            """Whole, it is put there and stands still; what the first two blows take of it, and it is brought back. (When they fall is not
            compared: a player's ticks are loops, of which a tick of the game that is stepped has one more or one less.)"""
            stands(middle(0))
            p.console(f"effect give {b.name} minecraft:instant_health 1 4")
            p.run(12)
            health = [b.health]
            x, y, z = p.at(0, 0, 0)
            stands(f"{x + dx} {y} {z + 0.5}")
            blows: list = []
            while len(blows) < 2 and len(health) < 12:      # (no more of them: it would die)
                p.run(1)
                health.append(b.health)
                blows = [round(was - now, 4) for was, now in zip(health, health[1:]) if now < was]
            stands(middle(0))
            return [health[0], *blows]
        p.console("difficulty normal")
        p.console("gamerule minecraft:natural_health_regeneration false")
        p.console("gamerule minecraft:immediate_respawn false")
        p.console(f"gamemode survival {b.name}")
        about(20.0)
        for name, dx in (("at the line, within", 9.6), ("a foot over it", 9.8), ("outside", 11.0), ("at the end of the buffer", 15.0),
                         ("beyond the buffer", 15.01), ("ten beyond it", 25.0), ("just short of the next point", 29.99), ("on it", 30.0),
                         ("twenty four and a half", 39.5)):
            steps.append((name, {"it loses": loses(dx)}))
        for name, line in (("a buffer of none", "damage buffer 0"), ("more a block", "damage amount 4"), ("nothing", "damage amount 0")):
            border(line)
            steps.append((name, {"it loses": loses(11.25)}))
        # A mob is not asked; nor is a player in another mode.
        p.console(f"summon pig {p.w(14, 0, 3)} {{{STAYS},Tags:[t]}}")
        border("damage amount 6")
        p.console(f"gamemode creative {b.name}")
        stands(middle(14))
        p.run(30)
        steps.append(("a pig, and a creative player", {"pig": asked("@e[tag=t,limit=1]", "Health"), "player": asked(b.name, "Health")}))
        mark = len(a.chat)
        p.console(f"gamemode survival {b.name}")
        stands(middle(14))
        p.run(60)
        steps.append(("it kills", {"said": [m for m in a.said(mark) if "death" in json.dumps(m)], "screen": b.death_message}))
        about(20.0)
        b.send("client_command", mc.varint(0))
        for _ in range(5):
            p.sync()
        b.send("player_loaded")
        p.run(3)
        p.console(f"gamemode creative {b.name}")
        p.console(f"tp {b.name} {p.w(-2, 0, 0)}")
        p.console("gamerule minecraft:natural_health_regeneration true")
        clear()
        as_made()

    # ---------------------------------------------------------------- blocks
    if wants("border_blocks"):
        steps = out["border_blocks"]
        about(20.0)
        for name, x in (("within", 8), ("the last block within", 9), ("the first outside", 10), ("outside", 13)):
            for at, what in (((x, 0, 0), "chest"), ((x, 1, 0), 'hopper[facing=down]{Items:[{Slot:0b,id:"minecraft:stone",count:5}]}'),
                             ((x, 0, 3), 'furnace{Items:[{Slot:0b,id:"minecraft:beef",count:1},{Slot:1b,id:"minecraft:coal",count:1}]}'),
                             ((x, 0, 5), 'campfire{Items:[{Slot:0b,id:"minecraft:beef",count:1}],CookingTimes:[I;0,0,0,0],CookingTotalTimes:[I;600,0,0,0]}'),
                             ((x, 0, 7), "piston[facing=up]"), ((x, 0, -3), "repeater[facing=west]"), ((x, 0, -5), "sticky_piston[facing=up]"),
                             ((x, 1, -5), "stone"), ((x, 0, -7), "tnt")):
                put(at, "air")
                put(at, what)
            put((x + 1, 0, 7), "redstone_block")
            put((x + 1, 0, -3), "redstone_block")
            put((x + 1, 0, -5), "redstone_block")
            p.run(1)
            soon = {"piston": block((x, 1, 7)), "sticky piston": block((x, 2, -5))}
            p.run(30)
            got = {what: json.dumps(p.said(a, f"data get block {p.w(*at)} {path}")) for what, at, path in (
                ("chest", (x, 0, 0), "Items"), ("furnace", (x, 0, 3), "cooking_time_spent"), ("campfire", (x, 0, 5), "CookingTimes"))}
            steps.append((f"blocks that work, {name}", {**got, "soon": soon, "piston": block((x, 1, 7)), "sticky piston": block((x, 2, -5)),
                                                        "repeater": block((x, 0, -3)), "furnace is lit": block((x, 0, 3))}))
            p.console(f"fill {p.w(x, 0, -8)} {p.w(x + 1, 3, 8)} air")
            p.run(2)
            clear()
        for name, piston, row in (("one block over the line", 7, (8, 9)), ("one within it", 6, (7, 8)), ("one that is over it", 9, (10,)),
                                  ("a head that ends over it", 9, ()), ("one drawn out of it", 8, ())):
            kind = "sticky_piston" if "drawn" in name else "piston"
            put((piston, 0, 0), f"{kind}[facing=east]")
            for x in row:
                put((x, 0, 0), "stone")
            put((piston, 0, 1), "redstone_block")
            p.run(4)
            if "drawn" in name:
                put((10, 0, 0), "stone")
                put((piston, 0, 1), "air")
                p.run(4)
            steps.append((f"a piston pushes {name}", {"row": [block((x, 0, 0)) for x in range(piston, 13)]}))
            p.console(f"fill {p.w(5, 0, 0)} {p.w(13, 0, 1)} air")
            p.run(3)
        # A dragon egg that is clicked, a chorus fruit, an enderman: they come within it.
        as_made()

    # ---------------------------------------------------------------- hands
    if wants("border_hands"):
        steps = out["border_hands"]
        # The line is a block east of the place's middle: x = 0 is within, x = 1 is not.
        about(20.0, -9.0)
        p.console(f"tp {a.name} {middle(-2)} -90 0")
        p.sync()
        seq = [7000]

        def hold(item: str | None, count: int = 1) -> None:
            a.send("set_carried_item", struct.pack(">h", 0))
            a.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(mc.ITEM[item] if item else 0, count if item else 0))
            p.sync()

        def click(at: tuple, face: int = UP, cursor: tuple = (0.5, 1.0, 0.5)) -> None:
            seq[0] += 1
            a.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*p.at(*at)) + mc.varint(face) + struct.pack(">fff", *cursor) + b"\x00\x00" + mc.varint(seq[0]))
            p.sync()

        def use(yaw: float, pitch: float) -> None:
            seq[0] += 1
            a.send("use_item", mc.varint(0) + mc.varint(seq[0]) + struct.pack(">ff", yaw, pitch))
            p.sync()

        def row(z: int, y: int = 0) -> list:
            return [block((x, y, z)) for x in range(-1, 4)]
        for name, x in (("within", 0), ("outside", 1)):
            mark = len(a.chat)
            hold("kStone")
            click((x, -1, 0))
            steps.append((f"a stone, {name}", {"row": row(0), "said": a.said(mark)}))
            a.send("player_action", mc.varint(0) + mc.pack_block_pos(*p.at(x, -1, 2)) + b"\x01" + mc.varint(seq[0] + 1))
            seq[0] += 1
            p.run(1)
            steps.append((f"a block is broken, {name}", {"row": row(2, -1)}))
            put((x, -1, 2), "grass_block")
            put((x, 0, 1), "lever[face=floor]")
            hold(None)
            click((x, 0, 1), cursor=(0.5, 0.3, 0.5))
            steps.append((f"a lever, {name}", {"row": row(1)}))
            put((x, 0, 1), "air")
            hold("kPigSpawnEgg")
            before = len([e for e in a.entities.values() if e.type == mc.ENTITY_TYPE["kPig"]])
            click((x, -1, 3))
            p.run(1)
            steps.append((f"a spawn egg, {name}", {"pigs": len([e for e in a.entities.values() if e.type == mc.ENTITY_TYPE["kPig"]]) - before}))
            clear()
            hold("kWaterBucket")
            use(-90.0, 28.4 if x else 39.0)     # (its eyes are 1.62 up, two blocks from the middle of the one and three from the other's)
            p.run(1)
            steps.append((f"a bucket of water, {name}", {"row": row(0)}))
            p.console(f"fill {p.w(-9, 0, -9)} {p.w(9, 0, 9)} air")
            p.run(2)
        hold("kStone")
        put((0, 0, 0), "stone")
        click((0, 0, 0), EAST, (1.0, 0.5, 0.5))
        steps.append(("a stone against one within, over the line", {"row": row(0)}))
        p.console(f"fill {p.w(-1, 0, 0)} {p.w(3, 0, 0)} air")
        hold("kRedBed")
        click((0, -1, 0))
        steps.append(("a bed whose head is outside", {"row": row(0)}))
        click((-1, -1, 0))
        steps.append(("...within", {"row": row(0)}))
        p.console(f"fill {p.w(-1, 0, 0)} {p.w(3, 0, 0)} air")

        def only(kind: str):
            (one,) = [e for e in a.entities.values() if e.type == mc.ENTITY_TYPE[kind]]
            return one
        # Whom one may hit and touch: by the block it is in.
        for name, x in (("within", 0), ("outside", 1)):
            for kind, summoned, tag in (("kPig", "pig", STAYS + ",Health:10f"), ("kArmorStand", "armor_stand", ""), ("kMinecart", "minecart", ""),
                                        ("kOakBoat", "oak_boat", "")):
                at = p.at(x, 0, 0)
                p.console(f"summon {summoned} {at[0] + 0.5} {at[1]} {at[2] + 0.5} {{Tags:[t],{tag}}}".replace(",}", "}"))
                p.run(3)
                hold("kSaddle" if kind == "kPig" else "kDiamondHelmet" if kind == "kArmorStand" else None)
                a.send("interact", mc.interact(only(kind).id))
                p.run(2)
                got = {"equipment": asked("@e[tag=t,limit=1]", "equipment"), "rides": asked(a.name, "RootVehicle.Entity.id")}
                p.console(f"ride {a.name} dismount")
                p.console(f"tp {a.name} {middle(-2)} -90 0")
                p.run(1)
                hold(None)
                p.run(30)
                a.send("attack", mc.varint(only(kind).id))
                p.run(2)
                a.send("attack", mc.varint(only(kind).id) if [e for e in a.entities.values() if e.type == mc.ENTITY_TYPE[kind]] else mc.varint(1 << 20))
                p.run(2)
                steps.append((f"{summoned}, {name}", {**got, "struck": asked("@e[tag=t,limit=1]", "Health")}))
                clear()
            put((x, 1, 0), "stone")
            put((x, 0, 2), "oak_fence")
            at = p.at(x, 1, 1)
            for kind, summoned, tag in (("kItemFrame", "item_frame", "Facing:3b"), ("kPainting", "painting", 'facing:0b,variant:"minecraft:kebab"'),
                                        ("kLeashKnot", "leash_knot", "")):
                where = (at[0], at[1], at[2]) if kind != "kLeashKnot" else p.at(x, 0, 2)
                p.console(f"summon {summoned} {where[0]} {where[1]} {where[2]} {{Tags:[t],block_pos:[I;{where[0]},{where[1]},{where[2]}],{tag}}}".replace(",}", "}"))
                p.run(1)
                there = [e for e in a.entities.values() if e.type == mc.ENTITY_TYPE[kind]]
                got = {"there": len(there)}
                if there:
                    if kind == "kItemFrame":
                        hold("kStick")
                        a.send("interact", mc.interact(there[0].id))
                        p.run(1)
                        got["holds"] = asked("@e[tag=t,limit=1]", "Item.id")
                    hold(None)
                    for _ in range(2):
                        a.send("attack", mc.varint(there[0].id))
                        p.run(1)
                    got["after two blows"] = len([e for e in a.entities.values() if e.type == mc.ENTITY_TYPE[kind]])
                steps.append((f"{summoned}, {name}", got))
                clear()
            p.console(f"fill {p.w(-1, 0, 0)} {p.w(3, 2, 2)} air")
        as_made()

    # ---------------------------------------------------------------- what they shoot
    if wants("border_shots"):
        steps = out["border_shots"]
        about(20.0)
        me = "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(a.name)))
        for name, x in (("within", 9), ("outside", 10), ("further out", 13)):
            for what, target, shot in (("TNT and a burning arrow", "tnt", f"arrow {{Fire:200s,Owner:{me},"),
                                       ("a campfire and a burning arrow", "campfire[lit=false]", f"arrow {{Fire:200s,Owner:{me},"),
                                       ("a decorated pot and an arrow", "decorated_pot", f"arrow {{Owner:{me},"),
                                       ("...of nobody's", "decorated_pot", "arrow {"),
                                       ("a chorus flower and a snowball", "chorus_flower", f"snowball {{Owner:{me},"),
                                       ("a target and an arrow", "target", f"arrow {{Owner:{me},"),
                                       ("fire set by a fireball", "stone", f"small_fireball {{Owner:{me},")):
                put((x, 0, 0), "end_stone" if "chorus" in target else "stone")
                put((x, 1, 0), target)
                kind, rest = shot.split(" {", 1)
                at = p.at(x, 1, 0)
                p.console(f"summon {kind} {at[0] + 0.5} {at[1] + 2.5} {at[2] + 0.5} {{Motion:[0d,-1d,0d],{rest}}}".replace(",}", "}"))
                p.run(6)
                steps.append((f"{what}, {name}", {"block": block((x, 1, 0)), "over it": block((x, 2, 0)), "TNT": len([e for e in a.entities.values() if e.type == mc.ENTITY_TYPE["kTnt"]])}))
                p.console(f"fill {p.w(x, 0, 0)} {p.w(x, 3, 0)} air")
                clear()
        # A place that a chorus fruit or a pearl takes one to: within it.
        about(5.0, 0.0, 0.0)
        stands(middle(0))
        inside = True
        for _ in range(6):
            p.console(f"item replace entity {b.name} weapon.mainhand with minecraft:chorus_fruit")
            p.console(f"gamemode survival {b.name}")
            b.send("use_item", mc.varint(0) + mc.varint(1) + struct.pack(">ff", 0.0, 0.0))
            for _ in range(40):
                p.lock.mark()
            p.sync()
            x, _, z = p.at(0, 0, 0)
            b.pos[1] = -60.0        # (one comes out up to a block over the ground, and falls)
            b.send("move_player_pos", struct.pack(">dddB", *b.pos, 1))
            inside = inside and abs(b.pos[0] - x) <= 2.5 and abs(b.pos[2] - z) <= 2.5
        steps.append(("chorus fruits", {"always within": inside}))
        p.console(f"gamemode creative {b.name}")
        p.console(f"clear {b.name}")
        p.console(f"tp {b.name} {p.w(-2, 0, 0)}")
        clear()
        as_made()

    # ---------------------------------------------------------------- a portal's other side
    if wants("border_portal"):
        steps = out["border_portal"]
        x, y, z = p.at(0, 0, 0)
        nx, nz = x // 8, z // 8
        there = "execute in minecraft:the_nether run "

        def crosses(dimension: str) -> None:
            for _ in range(200):
                p.run(1)
                if b.dimension == dimension:
                    break
            p.lock.chunks(b)
            b.send("player_loaded")
            for _ in range(5):
                p.sync()

        def portal(x0: int, x1: int) -> list:
            """What there is of a portal over the grass about the place, from A's eyes, who is taken there."""
            p.console(f"tp {a.name} {middle((x0 + x1) // 2, 6)}")
            p.sync()
            p.lock.chunks(a)
            p.sync()
            made = {mc.BLOCK["kObsidian"]: "O", mc.BLOCK["kNetherPortal"]: "P", mc.BLOCK["kNetherPortal"] + 1: "Q"}
            return [f"{made[block((i, j, k))]} {i} {j} {k}" for i in range(x0, x1) for j in range(-1, 6) for k in range(-20, 21) if block((i, j, k)) in made]
        # (A frame over the roof of the nether, where it is as empty on either server.)
        p.console(f"{there}tp {b.name} {nx + 2} 140 {nz + 3.5}")
        crosses("minecraft:the_nether")
        for line in (f"fill {nx - 3} 139 {nz - 3} {nx + 5} 139 {nz + 5} stone", f"fill {nx} 139 {nz} {nx + 3} 143 {nz} obsidian",
                     f"fill {nx + 1} 140 {nz} {nx + 2} 142 {nz} air", f"setblock {nx + 1} 140 {nz} fire"):
            p.console(there + line)
        p.run(2)
        # (Which chunks are in the world as the search begins is part of where a portal is made: who has been about is gone for a while by then -
        # a vanilla game that stands lets go of no chunk -, or stands so many chunks away.)
        for name, dx, chunks in (("there is none within it: one is made", 100.0, None), ("the one there is lies outside: another is made", 40.0, None),
                                 ("...somebody is two chunks away", 200.0, 2), ("...three", 400.0, 3), ("...four", 600.0, 4), ("...five", 800.0, 5)):
            about(40.0, dx)
            line = x + int(dx) - 19
            for to in (x + 2000.5, *([((line >> 4) + chunks) * 16 + 8.5] if chunks else [])):
                p.console(f"tp {a.name} {to} {y} {z + 6.5}")
                p.sync()
                p.lock.chunks(a)
                p.run(20)
            p.console(f"{there}tp {b.name} {nx + 2} 140 {nz + 0.5}")
            crosses("minecraft:overworld")
            steps.append((name, {"where": list(b.pos), "portal": portal(int(dx) - 24, int(dx) + 24)}))
            p.console(f"{there}tp {b.name} {nx + 2} 140 {nz + 3.5}")
            crosses("minecraft:the_nether")
        p.console(f"execute in minecraft:overworld run tp {b.name} {middle(-2)}")
        crosses("minecraft:overworld")
        p.console(f"tp {a.name} {middle(-2)}")
        p.sync()
        p.lock.chunks(a)
        as_made()

    # ---------------------------------------------------------------- the world's spawn
    if wants("border_spawn"):
        steps = out["border_spawn"]
        was = mc.Reader(bytes.fromhex(next(data for name, data in reversed(a.log) if name == "set_default_spawn_position")))
        was.str()
        bx, by, bz = mc.unpack_block_pos(was.u64())
        p.console("gamerule minecraft:respawn_radius 0")
        x, _, z = p.at(0, 0, 0)

        def told(client, since: int) -> list:
            return [data for name, data in client.log[since:] if name == "set_default_spawn_position"]

        def dies() -> dict:
            mark = len(b.log)
            p.console(f"kill {b.name}")
            p.run(2)
            b.send("client_command", mc.varint(0))
            for _ in range(5):
                p.sync()
            b.send("player_loaded")         # (until it has said so nothing hurts it)
            p.run(3)
            return {"where": list(b.pos), "told": told(b, mark)}
        p.console(f"setworldspawn {x + 6} -60 {z} 90 0")
        steps.append(("it is within the border", dies()))
        about(20.0, 20.0, 20.0)
        put((20, 3, 20), "stone")
        mark = len(b.log)
        p.run(1)
        p.sync()
        steps.append(("the border has left it out", {"told": told(b, mark), **{"dead": dies()}}))
        third = p.third("D")
        near = [round(third.pos[0] - (x + 6.5)), round(third.pos[2] - (z + 0.5))]
        steps.append(("a newcomer", {"told": told(third, 0), "at the spawn that was set": max(map(abs, near)) <= 1}))
        p.gone(third)
        mark = len(b.log)
        said = p.said(a, f"setworldspawn {x + 5} -60 {z}")
        p.sync()
        steps.append(("a spawn that is set outside", {"said": said, "told": told(b, mark), "dead": dies()}))
        put((20, 3, 20), "air")
        mark = len(b.log)
        as_made()
        p.run(1)
        steps.append(("and it is within again", {"told": told(b, mark), "dead": dies()}))
        p.console(f"setworldspawn {bx} {by} {bz} 0 0")
        p.console("gamerule minecraft:respawn_radius 10")
        p.console(f"tp {b.name} {p.w(-2, 0, 0)}")

    return {part: rows for part, rows in out.items() if rows}
