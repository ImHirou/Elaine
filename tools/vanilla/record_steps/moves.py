# SPDX-License-Identifier: GPL-3.0-or-later
"""What a client says of its place, and what a server says to that (docs/conventions/physics.md, "What a client says of its place"): walks
by the client's own rules over a block of every kind (tests/integration/body.py), where it is low and under water - nobody may be put back on
one server who is not on the other -, claims that no body makes good, who is lifted by a piston or a lid some ticks before its client knows,
who hangs in the air, and the same of what a player steers. `compare.py records_probe -k moves`."""
import json
import math
import struct

import body as client_body
import mcproto as mc

PARTS = {"moves_walks", "moves_low", "moves_claims", "moves_lifted", "moves_aloft", "moves_steered"}

STOPPED = 0.30000001192092896       # half as wide as a player is: how near its middle comes to a wall
TWO = [((3, 0, 0), "stone"), ((3, 1, 0), "stone")]              # a wall two high, west to east at 3
DOOR = "oak_door[facing=east,half={},open={}]"

# (what it is, what stands there, from where, to where it says it is, whether on the ground): places from the module's own.
CLAIMS = (
    ("up to a wall", TWO, (1.5, 0, 0.5), (3 - STOPPED, 0, 0.5), 1),
    ("a hair into it", TWO, (1.5, 0, 0.5), (3 - STOPPED + 0.000009, 0, 0.5), 1),
    ("a little into it", TWO, (1.5, 0, 0.5), (3 - STOPPED + 0.00002, 0, 0.5), 1),
    ("a quarter of a block into it", TWO, (1.5, 0, 0.5), (3 - STOPPED + 0.25, 0, 0.5), 1),
    ("into the middle of it", TWO, (1.5, 0, 0.5), (3.5, 0, 0.5), 1),
    ("through it", TWO, (1.5, 0, 0.5), (4.5, 0, 0.5), 1),
    ("through it, in the air", TWO, (1.5, 0, 0.5), (4.5, 0.5, 0.5), 0),
    ("over it", TWO, (1.5, 0, 0.5), (4.5, 2, 0.5), 0),
    ("past its corner", TWO, (2.4, 0, -0.35), (3.2, 0, -0.31), 1),
    ("round its corner, the long way first", TWO, (2.4, 0, -0.35), (3.9, 0, 0.4), 1),
    ("into the ground", [], (1.5, 0, 0.5), (1.5, -0.4, 0.5), 1),
    ("deep into the ground", [], (1.5, 0, 0.5), (1.5, -1.5, 0.5), 1),
    ("its head into a ceiling", [((1, 2, 0), "stone")], (1.5, 0, 0.5), (1.5, 0.5, 0.5), 0),
    ("through a ceiling", [((1, 2, 0), "stone")], (1.5, 0, 0.5), (1.5, 3, 0.5), 0),
    ("up a step", [((3, 0, 0), "oak_slab")], (2.5, 0, 0.5), (3.2, 0.5, 0.5), 1),
    ("through a step, on the ground", [((3, 0, 0), "oak_slab")], (2.5, 0, 0.5), (4.5, 0, 0.5), 1),
    ("into a step", [((3, 0, 0), "oak_slab")], (2.5, 0, 0.5), (3.2, 0, 0.5), 1),
    ("over a fence, as if it were a block high", [((3, 0, 0), "oak_fence")], (2.3, 1.0, 0.5), (3.5, 1.0, 0.5), 0),
    ("over a fence", [((3, 0, 0), "oak_fence")], (2.3, 1.5, 0.5), (3.5, 1.5, 0.5), 1),
    ("down through a carpet", [((1, 0, 0), "white_carpet")], (1.5, 0.0625, 0.5), (1.5, 0, 0.5), 1),
    ("through a door that is shut", [((3, 0, 0), DOOR.format("lower", "false")), ((3, 1, 0), DOOR.format("upper", "false"))],
     (2.4, 0, 0.5), (3.6, 0, 0.5), 1),
    ("through one that is open", [((3, 0, 0), DOOR.format("lower", "true")), ((3, 1, 0), DOOR.format("upper", "true"))],
     (2.4, 0, 0.5), (3.6, 0, 0.5), 1),
    ("down into scaffolding", [((1, 0, 0), "scaffolding")], (1.5, 1, 0.5), (1.5, 0.6, 0.5), 1),
    ("down through powder snow", [((1, 0, 0), "powder_snow")], (1.5, 1, 0.5), (1.5, 0.6, 0.5), 0),
    ("across a lily pad's edge", [((1, 0, 0), "lily_pad")], (1.5, 0.09375, 0.5), (1.5, 0.05, 0.5), 1),
    ("out of a block it is in", TWO, (3.5, 0, 0.5), (4.5, 0, 0.5), 1),
    ("within a block it is in", TWO, (3.5, 0, 0.5), (3.6, 0, 0.5), 1),
    ("out of one, through the next", TWO + [((5, 0, 0), "stone"), ((5, 1, 0), "stone")], (3.5, 0, 0.5), (6.5, 0, 0.5), 1),
    ("out of one, into the next", TWO + [((5, 0, 0), "stone"), ((5, 1, 0), "stone")], (3.5, 0, 0.5), (5.5, 0, 0.5), 1),
    ("into one beside it", TWO + [((3, 0, 1), "stone"), ((3, 1, 1), "stone")], (3.5, 0, 0.5), (3.5, 0, 1.2), 1),
    ("nine blocks through three walls", [((x, y, 0), "stone") for x in (3, 5, 7) for y in (0, 1)], (1.5, 0, 0.5), (8.7, 0, 0.5), 1),
)


def record(p) -> dict:
    out: dict[str, list] = {part: p.steps(part) for part in PARTS}
    a, b = p.a, p.b
    told: dict = {}
    read = [0]

    def wants(part: str) -> bool:
        return not p.only or part in p.only

    def lines(*all_of_them: str) -> None:
        for line in all_of_them:
            p.lock.console(line)
        p.console("scoreboard players list")

    def place(x: float, y: float, z: float) -> tuple:
        ox, oy, oz = p.at(0, 0, 0)
        return ox + x, oy + y, oz + z

    def put(blocks) -> None:
        lines(*(f"setblock {p.w(*at)} {block}" for at, block in blocks))

    def block(pos: tuple):
        """The state there, as A was told of it, else as its chunk came."""
        for name, data in a.log[read[0]:]:
            if name == "block_update":
                at, state = mc.parse_block_update(mc.Reader(bytes.fromhex(data)))
                told[at] = state
            elif name == "section_blocks_update":
                told.update(mc.parse_section_blocks_update(mc.Reader(bytes.fromhex(data))))
        read[0] = len(a.log)
        return told[pos] if pos in told else a.block_at(pos)

    def swept() -> None:
        lines(*(f"fill {p.w(-28, y, -28)} {p.w(28, y, 28)} {what}" for y, what in ((-1, "grass_block"), (0, "air"), (1, "air"), (2, "air"), (3, "air"), (4, "air"))),
              "kill @e[type=item]")
        p.sync()

    def watched(client) -> list:
        """The places the server puts this client from now on, as it answers them."""
        seen: list = []
        put_there = type(client)._put

        def note(r) -> None:
            put_there(client, r)
            seen.append(tuple(client.pos))
        client._put = note
        return seen

    def goes(client, at: tuple, ground: int = 1) -> None:
        client.pos = list(at)
        client.send("move_player_pos", struct.pack(">dddB", *at, ground))
        client.tick_end()

    def words(v) -> str:
        """The text of a component without its colours."""
        if isinstance(v, dict):
            return str(v.get("text", "")) + "".join(map(words, v.get("extra", [])))
        return v if isinstance(v, str) else json.dumps(v)

    def where(of) -> str:
        """Where the server has a client, or whatever a selector names."""
        said = p.said(a, f"data get entity {of if isinstance(of, str) else of.name} Pos")
        return words(said[0]["with"][-1]) if said and isinstance(said[0], dict) and "with" in said[0] else json.dumps(said)

    def sent(client, at: tuple, stands: int = 1) -> None:
        p.console("tp %s %r %r %r 0 0" % (client.name, *at))
        p.sync()
        goes(client, at, stands)
        p.sync()

    def b_is_high(at: tuple) -> dict:
        """How high B stands to the server, by a box that finds only an entity that it meets (EntitySelectorOptions: dx, dy, dz)."""
        x, y, z = at
        return {top: "notfound" not in where(f"@e[name={b.name},x={x - 0.1},y={y + top},z={z - 0.1},dx=0,dy=0,dz=0,limit=1]") for top in (0.3, 1.0, 1.7)}

    home = {c: place(-2, 0, 2 * i) for i, c in enumerate((a, b))}

    # ---------------------------------------------------------------- by the rules
    def begin_walks() -> dict:
        lines("effect give @a minecraft:resistance infinite 4 true", "effect give @a minecraft:water_breathing infinite 0 true",
              *(f"gamemode survival {c.name}" for c in (a, b)))
        return {c: watched(c) for c in (a, b)}

    def walks(steps: list, seen: dict, runs: list, ticks: int = 42) -> None:
        """(what it is led through, how, from where, how it is turned, its keys) of each: two at a time, each by a body of its own."""
        for two in zip(runs[::2], runs[1::2]):
            bodies = []
            for c, (_, _, at, turned, held) in zip((a, b), two):
                p.lock.console("tp %s %r %r %r 0 0" % (c.name, *place(*at)))
            p.sync()
            for c, (_, _, at, turned, held) in zip((a, b), two):
                one = client_body.Body(client_body.Blocks(block), place(*at))
                one.blocks.water = tuple(state for state in [mc.BLOCK["kWater"]] if block(tuple(math.floor(v) for v in place(*at))) == state)
                client_body.keys(one, turned, held)
                c.send("player_input", bytes([1 | (0x10 if one.jumps else 0) | (0x20 if one.sneaks else 0) | (0x40 if one.sprints else 0)]))
                c.send("player_command", mc.varint(c.entity_id) + mc.varint(1 if one.sprints else 2) + mc.varint(0))
                bodies.append(one)
                seen[c].clear()
            p.sync()                # (it stoops as its place has it, on either side: a player's ticks are the connection's)
            back: list = [[], []]
            for tick in range(ticks):
                for c, one, log in zip((a, b), bodies, back):
                    if seen[c]:
                        log.append((tick, *(round(v, 4) for v in seen[c][-1])))
                        one.put(seen[c][-1])
                        seen[c].clear()
                    one.tick()
                    packet = one.packet()
                    if packet:
                        c.pos = list(one.pos)
                        c.send(*packet)
                    c.tick_end()
                p.lock.mark()
            p.sync()
            for c, one, log, (name, way, *_) in zip((a, b), bodies, back, two):
                steps.append((f"{name}: {way}", {"put back": log + [("behind it", *spot) for spot in seen[c]], "where": where(c)}))

    def end_walks() -> None:
        for c in (a, b):
            c.send("player_input", b"\x00")
            c.send("player_command", mc.varint(c.entity_id) + mc.varint(2) + mc.varint(0))
            del c._put
            p.console(f"gamemode creative {c.name}")
            sent(c, home[c])
        lines("effect clear @a")
        swept()

    if wants("moves_walks"):
        seen = begin_walks()
        for first in range(0, len(client_body.LED_OVER), 44):
            swept()
            corners = {name: (-28 + 5 * (i % 11), -28 + 13 * (i // 11)) for i, name in enumerate(client_body.LED_OVER[first:first + 44])}
            put([((x + dx, dy, z + dz), what) for name, (x, z) in corners.items() for (dx, dy, dz), what in client_body.track(name)])
            p.sync()
            walks(out["moves_walks"], seen, [(name, way, (x + dx, dy, z + dz), turned, held) for name, (x, z) in corners.items()
                                             for way, (dx, dy, dz), turned, held in client_body.WAYS])
        end_walks()

    if wants("moves_low"):
        # Each tick of a client's has one of the server's behind it here (mark): who stoops does so by both of them.
        seen = begin_walks()
        swept()
        low = {name: (-28 + 5 * (i % 11), -28 + 15 * (i // 11)) for i, name in enumerate(client_body.LOW_OVER)}
        wet = {name: (-28 + 5 * i, 6) for i, name in enumerate(("stone", "oak_slab[type=top]"))}
        put([((x + dx, dy, z + dz), what) for lay, corners in ((client_body.passage, low), (client_body.basin, wet)) for name, (x, z) in corners.items()
             for (dx, dy, dz), what in lay(name)])
        p.sync()
        walks(out["moves_low"], seen, [(name, way, (x + dx, dy, z + dz), turned, held) for ways, corners in ((client_body.STOOPS, low), (client_body.SWIMS, wet))
                                       for name, (x, z) in corners.items() for way, (dx, dy, dz), turned, held in ways], 50)
        for y in (0, 1):
            swept()
            put([((1, i, 0), "scaffolding[distance=0]") for i in range(4)])
            sent(b, place(1.5, y, 0.5))
            p.run(2)
            out["moves_low"].append((f"in a scaffold, {y} up", {"where": where(b), "as high as": b_is_high(place(1.5, y, 0.5))}))
        end_walks()

    # ---------------------------------------------------------------- what no body makes good
    if wants("moves_claims"):
        steps = out["moves_claims"]
        seen_b = watched(b)
        for mode in ("survival", "creative"):
            lines(f"gamemode {mode} {b.name}", f"effect give {b.name} minecraft:resistance infinite 4 true")
            for name, blocks, at, to, ground in CLAIMS:
                swept()
                put(blocks)
                sent(b, place(*at), 0)
                seen_b.clear()
                goes(b, place(*to), ground)
                p.sync()
                steps.append((f"{name}, {mode}", {"put back": [tuple(round(v - o, 9) for v, o in zip(spot, p.at(0, 0, 0))) for spot in seen_b], "where": where(b)}))
        # Whom something else has hold of: who sneaks at an edge, who is in a web, who was put into a block, and whom a rule excuses.
        p.console(f"gamemode survival {b.name}")

        def claim(name: str, *ways: tuple) -> None:
            seen_b.clear()
            for to, ground in ways:
                goes(b, place(*to), ground)
                p.sync()
            steps.append((name, {"put back": len(seen_b), "where": where(b)}))
        for sneaks in (1, 0):
            swept()
            put([((1, y, 0), "stone") for y in range(3)])
            sent(b, place(1.5, 3, 0.5))
            b.send("player_input", bytes([0x20 * sneaks]))
            p.run(2)
            claim(f"over an edge, {'sneaking' if sneaks else 'upright'}", ((2.9, 3, 0.5), 0))
        for far in (0.2, 0.6):
            swept()
            put([((1, 0, 0), "cobweb"), ((1, 1, 0), "cobweb")])
            sent(b, place(1.5, 0, 0.5))
            p.run(2)
            claim(f"{far} of a block, in a web", ((1.5 + far, 0, 0.5), 1))
        swept()
        put(TWO)
        sent(b, place(1.5, 0, 0.5))
        put([((1, 0, 0), "stone"), ((1, 1, 0), "stone")])
        claim("out of what was set on it, through a wall", ((4.5, 0, 0.5), 1))
        claim("...and back again", ((1.5, 0, 0.5), 1))
        swept()
        put(TWO)
        for rule in ("false", "true"):
            p.console(f"gamerule minecraft:player_movement_check {rule}")
            sent(b, place(1.5, 0, 0.5))
            claim(f"through a wall, the rule {rule}", ((4.5, 0, 0.5), 1))
        sent(b, place(1.5, 0, 0.5))
        seen_b.clear()
        b.send("move_player_pos_rot", struct.pack(">dddffB", *place(4.5, 0, 0.5), 77.0, 33.0, 1))
        b.tick_end()
        p.sync()
        steps.append(("turned as it said", {"put back": len(seen_b), "turned": b.rot}))
        # A fall is over where it is put back, if it says that it stands. (No server heals it meanwhile.)
        lines(f"effect clear {b.name}", "difficulty normal", "gamerule minecraft:natural_health_regeneration false",
              *(f"setblock {p.w(3, y, 0)} stone" for y in range(9)))
        for ground in (1, 0):
            p.console(f"effect give {b.name} minecraft:instant_health 1 5")
            sent(b, place(1.5, 0, 0.5))
            p.run(12)
            mark, full = len(b.health_log), b.health
            for y in (8, 2):
                goes(b, place(1.5, y, 0.5), 0)
            goes(b, place(4.5, 2, 0.5), ground)
            p.sync()
            p.run(1)
            steps.append((f"it has fallen six blocks, and says {'that it stands' if ground else 'nothing of the ground'} behind the wall",
                          {"health": [full, *(health for health, _, _ in b.health_log[mark:])], "where": where(b)}))
        goes(b, place(1.5, 0, 0.5), 1)
        p.sync()
        p.run(1)
        steps.append(("...and is down, two blocks on", {"health": b.health}))
        lines("difficulty peaceful", "gamerule minecraft:natural_health_regeneration true")
        # The border: in the way, and nothing that one is "in".
        ox, _, oz = p.at(0, 0, 0)
        swept()
        lines(f"execute in minecraft:overworld run worldborder center {ox} {oz}", "execute in minecraft:overworld run worldborder set 8")
        for mode in ("survival", "creative"):
            p.console(f"gamemode {mode} {b.name}")
            for name, to in (("a little into the border", 3.9), ("through the border", 5.5)):
                sent(b, place(3.0, 0, 0.5))
                claim(f"{name}, {mode}", ((to, 0, 0.5), 1))
        lines("execute in minecraft:overworld run worldborder center 0 0", "execute in minecraft:overworld run worldborder set 59999968")
        # Who is a wall himself.
        p.console(f"summon shulker {ox + 3.5} {p.at(0, 0, 0)[1]} {oz + 0.5} {{NoAI:1b,AttachFace:0b}}")
        p.console(f"gamemode survival {b.name}")
        for name, to in (("into a shulker", (3.4, 0, 0.5)), ("through a shulker", (5.5, 0, 0.5)), ("onto a shulker", (3.4, 1, 0.5))):
            sent(b, place(1.5, 0, 0.5))
            claim(name, (to, 1))
        p.console("kill @e[type=shulker]")
        p.run(22)
        # A piston pushes it - which its client does by itself, a while before the server or after it -, and it says that it is where it
        # was, or where that will have put it, or a little further.
        for ticks in (1, 2, 3, 4):
            for name, x in (("where it was", 1.5), ("where that puts it", 2.31), ("half way", 1.9)):
                swept()
                sent(b, place(1.5, 0, 0.5))
                put([((0, 0, 0), "piston[facing=east]")])
                p.run(2)
                put([((0, 1, 0), "redstone_block")])
                p.run(ticks)
                claim(f"a piston has pushed it for {ticks} ticks, and it says that it is {name}", ((x, 0, 0.5), 1))
        # An answer that is another place is a claim as any other.
        put(TWO)
        sent(b, place(1.5, 0, 0.5))
        seen_b.clear()
        put_there = b._put

        def answers_elsewhere(r) -> None:
            number = r.varint()
            b._put = put_there
            b.send("accept_teleportation", mc.varint(number) + struct.pack(">dddff", *place(4.5, 0, 0.5), 0.0, 0.0))
        b._put = answers_elsewhere
        p.console("tp %s %r %r %r 0 0" % (b.name, *place(1.6, 0, 0.5)))
        p.sync()
        p.sync()
        steps.append(("the answer to a teleport is behind the wall", {"put back": len(seen_b), "where": where(b)}))
        del b._put
        p.console(f"gamemode creative {b.name}")
        sent(b, home[b])
        swept()

    # ---------------------------------------------------------------- what lifts it, before its client knows
    if wants("moves_lifted"):
        steps = out["moves_lifted"]
        lines(f"gamemode survival {b.name}", f"effect give {b.name} minecraft:resistance infinite 4 true")
        seen_b = watched(b)
        sequence = [0]

        def opens() -> None:                    # A looks into the box
            sequence[0] += 1
            a.send("use_item_on", mc.varint(0) + mc.pack_block_pos(*p.at(1, 0, 0)) + mc.varint(4) + struct.pack(">fff", 0.0, 0.5, 0.5) + b"\x00\x00" +
                   mc.varint(sequence[0]))
            p.sync()

        def powers() -> None:
            put([((0, 0, 0), "redstone_block")])

        class Lifted(client_body.Body):
            """A client on what comes up under it: its own piston's head, or lid, begins when it hears of it, and pushes it when it has been and
            has said where it is (ClientLevel: tickEntities, then the block entities': PistonMovingBlockEntity.moveCollidedEntities,
            ShulkerBoxBlockEntity's)."""

            def __init__(self, y: float, lid: bool, throws: bool):
                x, self.floor, z = place(1, 0, 0)
                grass = mc.BLOCK["kGrassBlock"]
                super().__init__(client_body.Blocks(lambda at: grass if at[1] < self.floor else 0), place(1.5, y, 0.5))
                self.from_y, self.lid, self.throws, self.progress = y, lid, throws, 0.0
                self.blocks.walls = [(x, self.floor, z, x + 1.0, self.floor + y, z + 1.0)]
                self.take_pose()

            def _rises(self, to: float) -> None:
                x0, y0, z0, x1, _, z1 = self.blocks.walls[0]
                self.blocks.walls = [(x0, y0, z0, x1, self.floor + self.from_y + to, z1)]

            def comes_up(self) -> None:
                if self.progress >= 1.0:
                    return
                was, self.progress = self.progress, min(client_body.f32(self.progress + (client_body.f32(0.1) if self.lid else 0.5)), 1.0)
                up = self.progress - was
                if not self.lid:
                    up = min(self.floor + self.from_y + self.progress - self.pos[1], up)
                if self.lid or up > 0:
                    own = self.vel
                    self.vel = [0.0, up + 0.01, 0.0]        # (Entity.move, of what is pushed: its speed is what it was)
                    self.move()
                    self.vel = [own[0], 1.0 if self.throws else own[1], own[2]]
                self._rises(self.progress * 0.5 if self.lid else self.progress)
        for name, blocks, y, starts, throws in (
                ("the lid of a box", [((1, 0, 0), "shulker_box")], 1.0, opens, False),
                ("a piston", [((1, 0, 0), "piston[facing=up]")], 1.0, powers, False),
                ("a stone on a piston", [((1, 0, 0), "piston[facing=up]"), ((1, 1, 0), "stone")], 2.0, powers, False),
                ("a slime block on a piston", [((1, 0, 0), "piston[facing=up]"), ((1, 1, 0), "slime_block")], 2.0, powers, True)):
            for behind in range(-1, 5):
                swept()
                put(blocks)
                sent(a, home[a])
                sent(b, place(1.5, y, 0.5))
                p.run(2)
                seen_b.clear()
                one = Lifted(y, starts is opens, throws)
                for _ in range(3):              # (it stands: as fast as who does)
                    one.tick()
                starts()
                back, up = [], []
                for tick in range(14 if not throws else max(behind, 0) + 7):    # (a tick of this is some of the server's loops: eighty of them in
                    # the air, on its way up, and it would be out)
                    p.run(1)
                    if seen_b:
                        back.append((tick, round(seen_b[-1][1] - one.floor, 6)))
                        one.put(seen_b[-1])
                        seen_b.clear()
                    if tick < behind or behind < 0:
                        continue
                    one.tick()
                    up.append(round(one.pos[1] - one.floor, 6))
                    packet = one.packet()
                    if packet:
                        b.pos = list(one.pos)
                        b.send(*packet)
                    b.tick_end()
                    one.comes_up()
                p.sync()
                steps.append((f"{name}, " + ("and its client says nothing" if behind < 0 else f"{behind} ticks before its client knows"),
                              {"said": up, "put back": back + [round(at[1] - one.floor, 6) for at in seen_b], "where": where(b)}))
                goes(b, (one.pos[0], one.pos[1] - 0.3, one.pos[2]), 0)          # (...and it comes down)
        # The top of a boat: a client knows its place as it was last told, to a four thousandth of a block and more as it glides there.
        for off in (-0.003, -0.0005, -0.000009, 0.0, 0.0005, 0.003):
            swept()
            sent(b, place(1.5, 1.2, 0.5), 0)
            x, y, z = place(1.5, 0, 0.5)
            p.console(f"summon oak_boat {x} {y} {z} {{Tags:[t]}}")
            p.run(2)
            seen_b.clear()
            for to in ((1.5, 0.5625 + off, 0.5), (1.6, 0.5625 + off, 0.5), (1.7, 0.5625 + off, 0.6)):
                goes(b, place(*to), 1)
                p.sync()
            steps.append((f"on a boat, {off} over its top", {"put back": len(seen_b), "where": where(b)}))
            p.console("kill @e[tag=t]")
            p.run(22)
        del b._put
        lines(f"gamemode creative {b.name}", f"effect clear {b.name}")
        sent(b, home[b])
        swept()

    # ---------------------------------------------------------------- who hangs in the air
    if wants("moves_aloft"):
        steps = out["moves_aloft"]

        UP = ((8.5, 5, 0.5), 0)

        def hangs(name: str, *before: str, words: tuple = (UP, UP), blocks: tuple = (), loops: int = 130, behind: tuple = ()) -> None:
            """One more client says so and no more; is it put out, a hundred and thirty loops later? (By the first word of two it left
            what it stood on - "playerStandsOnSomething" -, and does not hang before the second.)"""
            swept()
            put(blocks)
            c = p.third(f"who hangs, {len(steps)}")      # (another each time: one who comes back is where it was put out, and hangs there)
            lines(f"gamemode survival {c.name}", *(line.format(c.name) for line in before))
            sent(c, place(8.5, 0, 0.5))
            for at, ground in words:
                goes(c, place(*at), ground)
                p.sync()
            for i in range(loops):         # (a mark is a loop at the least)
                if c.put_out is not None or c not in p.lock.bots:
                    break
                if i == 30:
                    lines(*(line.format(c.name) for line in behind))
                p.lock.mark()
            steps.append((name, {"put out": c.put_out}))
            p.gone(c)
        hangs("five blocks up")
        hangs("...with one word", words=(UP,))
        hangs("...and says that it stands", words=(((8.5, 5, 0.5), 1),) * 2)
        hangs("half a block up", words=(((8.5, 0.5, 0.5), 0),) * 2)
        hangs("just as far as is not on the ground", words=(((8.5, 0.62, 0.5), 0),) * 2)
        hangs("beside a blade of grass", blocks=(((8, 4, 0), "dirt"), ((8, 5, 0), "short_grass")))
        hangs("on a block", words=(((8.5, 5, 0.5), 1),) * 2, blocks=(((8, 4, 0), "stone"),))
        hangs("its last word was of falling", words=(UP, ((8.5, 4.9, 0.5), 0)))
        hangs("...a little", words=(UP, ((8.5, 4.98, 0.5), 0)))
        hangs("it levitates", "effect give {} minecraft:levitation infinite 0 true")
        hangs("it is creative", "gamemode creative {}")
        hangs("it watches", "gamemode spectator {}")
        hangs("it weighs nothing", "attribute {} minecraft:gravity base set 0")
        hangs("it weighs twice as much", "attribute {} minecraft:gravity base set 0.16")
        hangs("it comes down in time", words=(UP, ((8.5, 0, 0.5), 1)))
        hangs("it is killed", behind=("kill {}",))
        swept()

    # ---------------------------------------------------------------- what it steers
    if wants("moves_steered"):
        steps = out["moves_steered"]
        STILL = 'NoAI:1b,Tags:[t],attributes:[{id:"minecraft:movement_speed",base:0.2d}],equipment:{saddle:{id:"minecraft:saddle",count:1}},Tame:1b'

        def says(at: tuple, ground: bool = True) -> list:
            mark = len(b.vehicle_moves)
            b.send("move_vehicle", mc.move_vehicle(*place(*at), -90.0, 0.0, ground))
            b.tick_end()
            p.sync()
            return [tuple(round(v - o, 6) for v, o in zip(m[:3], p.at(0, 0, 0))) for m in b.vehicle_moves[mark:]]
        THREE = [((4, y, 0), "stone") for y in range(3)]
        for kind, tag, width in (("horse", STILL, 1.3964844), ("oak_boat", "Tags:[t]", 1.375)):
            stopped = 4 - width / 2
            for name, blocks, at, to in (
                    ("up to a wall", THREE, (1.5, 0, 0.5), (stopped - 0.001, 0, 0.5)), ("a little into it", THREE, (1.5, 0, 0.5), (stopped + 0.1, 0, 0.5)),
                    ("into the middle of it", THREE, (1.5, 0, 0.5), (4.5, 0, 0.5)), ("through it", THREE, (1.5, 0, 0.5), (6.5, 0, 0.5)),
                    ("over a step", [((4, 0, 0), "stone")], (1.5, 0, 0.5), (4.0, 1, 0.5)), ("through a step", [((4, 0, 0), "stone")], (1.5, 0, 0.5), (6.5, 0, 0.5)),
                    ("into the ground", [], (1.5, 0, 0.5), (1.5, -0.5, 0.5)), ("eleven blocks off", [], (1.5, 0, 0.5), (12.6, 0, 0.5)),
                    ("on a scaffold, down", [((1, 0, 0), "scaffolding"), ((0, 0, 0), "scaffolding"), ((2, 0, 0), "scaffolding")], (1.5, 1, 0.5), (1.5, 0.7, 0.5))):
                swept()
                put(blocks)
                x, y, z = place(*at)
                lines(f"summon {kind} {x} {y} {z} {{Rotation:[-90f,0f],{tag}}}", f"ride {b.name} mount @e[tag=t,limit=1]")
                p.sync()
                p.sync()
                steps.append((f"{kind}: {name}", {"told": says(to), "where": where("@e[tag=t,limit=1]")}))
                lines(f"ride {b.name} dismount", "kill @e[tag=t]")
                p.run(22)
        # Who sits there and does not steer: told where it is, at once and then not for a second, unless it is off by more than a block.
        x, y, z = place(1.5, 0, 0.5)
        lines(f"summon horse {x} {y} {z} {{NoAI:1b,Tame:1b,Tags:[t]}}", f"ride {b.name} mount @e[tag=t,limit=1]")
        p.sync()
        steps.append(("a horse that wears no saddle", {"half a block on": says((2.0, 0, 0.5)), "again": says((2.0, 0, 0.5)), "three blocks on": says((4.5, 0, 0.5))}))
        lines(f"ride {b.name} dismount", "kill @e[tag=t]")
        p.run(22)
        # In the air, for as long as its weight lets it.
        for kind, tag, loops in (("oak_boat", "Tags:[t]", 240), ("happy_ghast", 'NoAI:1b,Tags:[t],equipment:{body:{id:"minecraft:red_harness",count:1}}', 240)):
            c = p.third("D")
            p.console(f"gamemode survival {c.name}")
            x, y, z = place(8.5, 0, 6.5)
            p.console("tp %s %r %r %r" % (c.name, x, y, z - 4))
            p.sync()
            lines(f"summon {kind} {x} {y} {z} {{{tag}}}", f"ride {c.name} mount @e[tag=t,limit=1]")
            p.sync()
            p.sync()
            for up in (3.0, 4.0):
                c.send("move_vehicle", mc.move_vehicle(x, y + up, z, 0.0, 0.0, False))
                c.tick_end()
                p.sync()
            for _ in range(loops):
                if c.put_out is not None or c not in p.lock.bots:
                    break
                p.lock.mark()
            steps.append((f"{kind}: four blocks up", {"put out": c.put_out}))
            p.gone(c)
            p.console("kill @e[tag=t]")
            p.run(22)
        sent(b, home[b])
        swept()
    return out
