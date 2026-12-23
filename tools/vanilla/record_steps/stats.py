# SPDX-License-Identifier: GPL-3.0-or-later
"""Statistics (src/server/records/stats.*): what a player's own ways are counted as - on foot, in the air, in water, on a ladder, on wings,
on what it rides -, what a fall, a sleep, a death and a portal do to them, and what who comes back is told.

A step is one question (REQUEST_STATS) and all of what answers it, whatever is counted by whom: of a number how much more it is than the
last that was told; of one that a tick counts - how many of those there were between two questions is nobody's to say - whether it was
told at all, and whether it was nought."""
import struct

import mcproto as mc

PARTS = {"stat_ways", "stat_jumps", "stat_answers", "stat_falls", "stat_water", "stat_wings", "stat_rides", "stat_lives", "stat_order", "stat_asked", "stat_kept", "stat_crossing"}

TIMES = {"custom/minecraft:" + name for name in ("play_time", "total_world_time", "time_since_death", "time_since_rest", "sneak_time")}
SHIFT = 0x20        # player_input: the sneak key
SADDLE = 'equipment:{saddle:{id:"minecraft:saddle",count:1}}'


def record(p) -> dict:
    a, out = p.a, {}
    x, y, z = p.at(0, 0, 0)
    x, y, z = x + 0.5, float(y), z + 0.5
    me = mc.varint(a.entity_id)

    def told(c) -> dict:
        """What the client is told as it asks. (Whole loops have run by then: a vanilla server answers pings beside its own thread,
        any number of them before it reads a question.)"""
        before, mark = dict(c.stats), len(c.stat_packets)
        c.send("client_command", mc.varint(1))
        p.sync()
        (packet,) = c.stat_packets[mark:]
        return {name: ("nought" if n == 0 else "counted") if name in TIMES else n - before.get(name, 0) for name, n in packet.items()}

    def wanted(part: str) -> bool:
        return not p.only or part in p.only

    def rest(loops: int = 8) -> None:
        """Ticks of the players' own: the server's own body of one that has jumped is down again."""
        for _ in range(loops):
            p.sync()

    def go(px: float, py: float, pz: float, ground: bool = True, c=a) -> None:
        """The client says that it is there, in a tick of its own."""
        c.pos = [px, py, pz]
        c.send("move_player_pos", struct.pack(">dddB", px, py, pz, 1 if ground else 0))
        p.sync()

    def put(px: float, py: float, pz: float) -> None:
        p.console(f"tp {a.name} {px!r} {py!r} {pz!r}")
        rest()

    def mode(name: str) -> None:
        p.console(f"gamemode {name} {a.name}")
        p.sync()

    def command(action: int) -> None:
        a.send("player_command", me + mc.varint(action) + mc.varint(0))
        p.sync()

    def tired() -> float:
        """How tired A is of what it did (FoodData.exhaustionLevel): below four, or a little more."""
        return float(p.said(a, "data get entity @s foodExhaustionLevel")[0]["with"][1]["extra"][0]["text"])

    def cost(before: float) -> float:
        return round((tired() - before) % 4.0, 3) % 4.0     # (four of them are taken off it as one point of food)

    def answers(dx: float, dy: float, dz: float) -> tuple:
        """The next time A is put somewhere, its client does not answer; the second of what this gives has it answer, from so far beside that.
        In between the server has ticks, as over any line: one that is answered at once a vanilla server hears before its next, for it
        carries out a command ahead of that and sends what comes of it there and then, and this one does not. The first: where A was put
        from now on, as they came."""
        put: list = []
        held: list = []

        def hold(r) -> None:
            number = r.varint()
            r.i -= len(mc.varint(number))
            if put:                             # (somewhere else before it has answered: that it answers as always)
                type(a)._put(a, r)
                return put.append(list(a.pos))
            a.send = lambda *_: None            # (what it is told is taken in as always, but for the answer)
            try:
                type(a)._put(a, r)
            finally:
                del a.send
            put.append(list(a.pos))
            held.append(number)

        def answer() -> None:
            del a._put
            (number,) = held
            a.pos = [v + d for v, d in zip(a.pos, (dx, dy, dz))]
            inner = type(a)._put

            def again(r) -> None:
                inner(a, r)
                put.append(list(a.pos))

            a._put = again
            a.send("accept_teleportation", mc.varint(number) + struct.pack(">dddff", *a.pos, *a.rot))
            rest(3)
            del a._put

        a._put = hold
        return put, answer

    def beside(put: list) -> list:
        return [[round(v - w, 4) for v, w in zip(at, put[0])] for at in put]

    def whole() -> None:
        p.console(f"effect give {a.name} minecraft:instant_health 1 5 true")
        p.sync()

    def part(name: str) -> list:
        """The steps of a part, which begins with one who stands on the grass, a survivor, and has been told everything."""
        mode("survival")
        whole()
        put(x, y, z)
        told(a)
        return out.setdefault(name, [])

    # ---------------------------------------------------------------- on foot, and off the ground
    if wanted("stat_ways"):
        steps = part("stat_ways")
        for what, dx, dz in (("three blocks", 3.0, 0.0), ("five, across", -3.0, 4.0), ("two fifths of a hundredth", 0.004, 0.0),
                             ("three fifths", 0.006, 0.0), ("nothing", 0.0, 0.0)):
            go(a.pos[0] + dx, y, a.pos[2] + dz)
            steps.append((f"walks {what}", told(a)))
        command(1)
        go(a.pos[0] + 2.0, y, a.pos[2])
        steps.append(("sprints two", told(a)))
        command(2)
        a.send("player_input", bytes([SHIFT]))
        rest(3)
        go(a.pos[0] + 1.0, y, a.pos[2])
        steps.append(("sneaks one", told(a)))
        a.send("player_input", bytes([0]))
        rest(3)
        told(a)
        p.sync()
        steps.append(("lets go of the key", told(a)))
        go(a.pos[0], y + 1.0, a.pos[2], False)
        steps.append(("jumps", told(a)))
        for what, dx, dy in (("half a block on, in the air", 0.5, 0.0), ("a quarter", 0.25, 0.0), ("half a block on and one up", 0.5, 1.0)):
            go(a.pos[0] + dx, a.pos[1] + dy, a.pos[2], False)
            steps.append((what, told(a)))
        go(a.pos[0] + 1.0, y, a.pos[2])
        steps.append(("comes down two, one on", told(a)))
        rest()
        go(a.pos[0], y + 0.5, a.pos[2])
        steps.append(("half a block up a step", told(a)))
        go(a.pos[0], y, a.pos[2])
        told(a)

        p.console(f"fill {p.w(6, 0, 8)} {p.w(6, 3, 8)} minecraft:stone")
        p.console(f"fill {p.w(5, 0, 8)} {p.w(5, 3, 8)} minecraft:ladder[facing=west]")
        put(x + 3, y, z + 8)
        told(a)
        go(x + 5, y, z + 8)
        steps.append(("walks on to a ladder", told(a)))
        for what, height, ground in (("climbs a block and a half off the ground", 1.5, False), ("half a block, and a little", 2.004, False),
                                     ("half a block, and more", 2.51, False), ("climbs down", 2.0, False), ("up, standing on it", 2.25, True)):
            go(x + 5, y + height, z + 8, ground)
            steps.append((what, told(a)))
        put(x, y, z)

        for name in ("creative", "spectator"):
            mode(name)
            put(x, y, z)
            told(a)
            go(x + 2, y, z)
            steps.append((f"{name}: two blocks on the ground", told(a)))
            go(x + 2, y + 5, z, False)
            steps.append((f"{name}: five up", told(a)))
            go(x + 4, y + 5, z, False)
            steps.append((f"{name}: two blocks in the air", told(a)))
            go(x + 4, y, z)
            steps.append((f"{name}: down again", told(a)))

    # ---------------------------------------------------------------- a jump behind a jump
    if wanted("stat_jumps"):
        steps = part("stat_jumps")
        time, jump = "custom/minecraft:play_time", "custom/minecraft:jump"

        def leap() -> tuple:
            """Up a block and down again, in one write between two questions: in which of its ticks that was, and whether it was a jump. None: over two ticks."""
            mark = len(a.stat_packets)
            up, down = (struct.pack(">dddB", x, y + dy, z, dy == 0.0) for dy in (1.0, 0.0))
            before = a.stats.get(jump, 0)
            a.send_together(("client_command", mc.varint(1)), ("move_player_pos", up), ("client_tick_end",), ("move_player_pos", down),
                            ("client_tick_end",), ("client_command", mc.varint(1)))
            while len(a.stat_packets) < mark + 2:
                p.lock.mark()
            first, second = a.stat_packets[mark:mark + 2]
            return None if time in second else a.stats[time], a.stats.get(jump, 0) - before

        # Its client is down with its next packet; the server's own body of it goes up as fast as the jump made it, tick after tick from
        # the ground, and stands again when that is used up. Until then it has nothing to jump from.
        told(a)
        seen: dict[int, set] = {}
        for i in range(200):                    # (how many ticks a mark takes is nobody's to say: until the last gap that is too short has been met, and the next)
            if i >= 27 and any(seen[gap] == {0} and seen.get(gap + 1) == {1} for gap in seen):
                break
            marks = i % 9
            rest()
            began, one = leap()
            for _ in range(marks):
                p.lock.mark()
            again, two = leap()
            if None not in (began, again) and one == 1:
                seen.setdefault(again - began, set()).add(two)
        none, some = [gap for gap, what in seen.items() if 0 in what], [gap for gap, what in seen.items() if 1 in what]
        print(f"  jumps, so many ticks apart: {dict(sorted(seen.items()))}")
        steps.append(("a second jump", {"is none up to so many ticks behind the first": max(none, default=None),
                                        "is one from so many on": min(some, default=None)}))

    # ---------------------------------------------------------------- falls
    if wanted("stat_falls"):
        steps = part("stat_falls")
        for i, block in enumerate(("grass_block", "hay_block", "slime_block", "honey_block", "stone")):
            at = (3 * i, -1, 4)
            p.console(f"setblock {p.w(*at)} minecraft:{block}")
            top = y - 0.0625 if block == "honey_block" else y
            for far in (1.99, 2.0, 5.005):
                put(x + at[0], top, z + 4)
                told(a)
                go(x + at[0], top + far, z + 4, False)
                go(x + at[0], top, z + 4)
                steps.append((f"{far} on to {block}", told(a)))
                rest()
                whole()
        p.console(f"fill {p.w(0, -1, 4)} {p.w(12, -1, 4)} minecraft:grass_block")
        # In two moves: what counts is all of it, as it ends.
        put(x, y, z)
        told(a)
        go(x, y + 6, z, False)
        go(x, y + 3, z, False)
        go(x + 1, y, z)
        steps.append(("six, in two moves", told(a)))
        whole()

    # ---------------------------------------------------------------- water: as deep as the knees, over the head
    if wanted("stat_water"):
        steps = part("stat_water")
        p.console(f"fill {p.w(2, 0, -4)} {p.w(6, 0, -2)} minecraft:water")
        p.console(f"fill {p.w(2, 0, -9)} {p.w(6, 2, -7)} minecraft:water")
        for name in ("survival", "creative", "spectator"):
            mode(name)
            put(x, y, z - 3)
            told(a)
            before = tired()
            go(x + 3, y, z - 3)
            steps.append((f"{name}: into shallow water", told(a) | {"what that cost": cost(before)}))
            go(x + 4, y + 0.25, z - 3)
            steps.append((f"{name}: on through it, and a little up", told(a)))
            go(x + 4, y + 0.5, z - 3)
            steps.append((f"{name}: up alone", told(a)))
            put(x, y, z - 8)
            told(a)
            go(x + 3, y, z - 8)
            steps.append((f"{name}: into deep water", told(a)))
            go(x + 4, y + 0.75, z - 8)
            steps.append((f"{name}: on through it, and up", told(a)))
            command(1)
            rest(4)
            go(x + 5, y + 0.75, z - 8)
            steps.append((f"{name}: and with the sprint key", told(a)))
            command(2)
            go(x + 6, y + 4, z - 8, False)
            steps.append((f"{name}: out of it, into the air", told(a)))
        mode("survival")
        put(x + 4, y + 10, z - 8)
        told(a)
        go(x + 4, y + 1, z - 8, False)
        steps.append(("a fall that ends in it", told(a)))
        put(x, y, z)
        p.console(f"fill {p.w(2, 0, -9)} {p.w(6, 2, -2)} minecraft:air")

    # ---------------------------------------------------------------- who is put somewhere by an offset, and has gone on by the time it answers
    if wanted("stat_answers"):
        steps = part("stat_answers")
        p.console(f"fill {p.w(2, 0, -4)} {p.w(6, 0, -2)} minecraft:water")
        p.console(f"fill {p.w(2, 0, -9)} {p.w(6, 2, -7)} minecraft:water")
        p.console(f"fill {p.w(6, 0, 8)} {p.w(6, 3, 8)} minecraft:stone")
        p.console(f"fill {p.w(5, 0, 8)} {p.w(5, 3, 8)} minecraft:ladder[facing=west]")
        for what, stands, line, on in (("on the ground", (0.0, 0.0), "~ ~ ~1", (0.5, 0.0, 0.0)),
                                       ("a jump", (0.0, 0.0), "~ ~ ~1", (0.0, 0.5, 0.0)),
                                       ("up in the air", (0.0, 0.0), "~ ~8 ~", (0.0, 0.5, 0.0)),
                                       ("down in the air", (0.0, 0.0), "~ ~8 ~", (0.0, -3.0, 0.0)),
                                       ("into shallow water", (1.0, 1.0), "~ ~ ~-4", (0.5, 0.0, 0.0)),
                                       ("up out of a leap into shallow water", (1.0, 1.0), "~ ~ ~-4", (0.5, 0.5, 0.0)),
                                       ("into deep water", (1.0, -4.0), "~ ~ ~-4", (0.5, 0.0, 0.0)),
                                       ("out of shallow water", (1.0, 1.0), "~1 ~ ~-4", (-0.9, 0.0, 0.0)),
                                       ("out of deep water", (1.0, -4.0), "~1 ~ ~-4", (-0.9, 0.0, 0.0)),
                                       ("from water to the ground, and on", (3.0, -3.0), "~-3 ~ ~", (-0.5, 0.0, 0.0)),
                                       ("on to a ladder", (4.0, 8.0), "~ ~ ~", (1.0, 0.0, 0.0)),
                                       ("up a ladder", (5.0, 8.0), "~ ~ ~", (0.0, 1.5, 0.0)),
                                       ("down a ladder", (5.0, 8.0), "~ ~2 ~", (0.0, -0.5, 0.0))):
            put(x + stands[0], y, z + stands[1])
            told(a)
            before = tired()
            where, answer = answers(*on)
            p.said(a, "tp @s " + line)          # (she herself: the server this is held against has no more of /execute than `in`)
            answer()
            steps.append((what, told(a) | {"what that cost": cost(before), "put": beside(where)}))
            go(a.pos[0], y, a.pos[2])
            steps.append((f"{what}: and down on the ground", told(a)))
            rest()
            whole()
        put(x, y, z)
        for of in ((2, 0, -9), (6, 2, -2)), ((5, 0, 8), (6, 3, 8)):
            p.console(f"fill {p.w(*of[0])} {p.w(*of[1])} minecraft:air")

    # ---------------------------------------------------------------- wings
    if wanted("stat_wings"):
        steps = part("stat_wings")
        p.console(f"item replace entity {a.name} armor.chest with minecraft:elytra")
        put(x, y + 30, z)
        told(a)
        command(6)
        for what, dx, dy in (("glides five", 3.0, -4.0), ("a thousandth", 0.001, 0.0), ("up", 0.0, 1.0)):
            go(a.pos[0] + dx, a.pos[1] + dy, z, False)
            steps.append((what, told(a)))
        put(x, y, z)
        p.console(f"item replace entity {a.name} armor.chest with minecraft:air")
        p.sync()

    # ---------------------------------------------------------------- what is ridden, and steered by whom it carries
    if wanted("stat_rides"):
        steps = part("stat_rides")
        for what, holds, more in (("oak_boat", None, ""), ("bamboo_chest_raft", None, ""), ("pig", "carrot_on_a_stick", SADDLE),
                                  ("strider", "warped_fungus_on_a_stick", SADDLE), ("horse", None, SADDLE + ",Tame:1b"),
                                  ("donkey", None, SADDLE + ",Tame:1b"), ("skeleton_horse", None, SADDLE + ",Tame:1b")):
            put(x, y, z)
            p.console(f"item replace entity {a.name} weapon.mainhand with minecraft:{holds or 'air'}")
            p.console(f"summon minecraft:{what} {x + 3!r} {y!r} {z!r} {{Tags:[\"ridden\"],NoAI:1b,Silent:1b,OnGround:1b,Rotation:[-90f,0f]"
                      f"{',' if more else ''}{more}}}")
            told(a)
            p.console(f"ride {a.name} mount @e[tag=ridden,limit=1]")
            rest(4)
            steps.append((f"{what}: gets on", told(a)))
            for how, dx, dz in (("two blocks", 5.0, 0.0), ("and one and a half", 5.0, 1.5)):
                a.send("move_vehicle", struct.pack(">dddffB", x + dx, y, z + dz, -90.0, 0.0, 1))
                rest(3)
                steps.append((f"{what}: {how}", told(a)))
            for how, up in (("five up", 5.0), ("and down again", 0.0)):
                a.send("move_vehicle", struct.pack(">dddffB", x + 5, y + up, z + 1.5, -90.0, 0.0, up == 0.0))
                rest(3)
                steps.append((f"{what}: {how}", told(a)))
            whole()
            go(x, y, z)
            steps.append((f"{what}: what it says of itself meanwhile", told(a)))
            p.console(f"ride {a.name} dismount")
            rest(3)
            p.console("kill @e[tag=ridden]")
            p.run(25)
            p.console("kill @e[type=item]")
            p.run(2)
        p.console(f"item replace entity {a.name} weapon.mainhand with minecraft:air")

    # ---------------------------------------------------------------- a sleep and a death
    if wanted("stat_lives"):
        steps = part("stat_lives")
        bx, by, bz = p.at(0, 0, 2)
        p.console("time set midnight")
        p.console(f"setblock {bx} {by} {bz} minecraft:red_bed[facing=south]")
        p.console(f"setblock {bx} {by} {bz + 1} minecraft:red_bed[facing=south,part=head]")
        p.sync()
        where, answer = answers(9.0, 0.0, 0.0)
        a.send("use_item_on", mc.varint(0) + mc.pack_block_pos(bx, by, bz) + mc.varint(1) + struct.pack(">fff", 0.5, 0.5, 0.5) + b"\x00\x00" + mc.varint(1))
        rest(2)
        answer()
        steps.append(("lies down, and says that it is nine blocks off", told(a) | {"put": beside(where)}))
        rest(2)
        steps.append(("sleeps on", told(a)))
        command(0)
        rest(3)
        steps.append(("gets up", told(a)))
        p.console(f"kill {a.name}")
        rest(2)
        steps.append(("dies", told(a)))
        rest(2)
        steps.append(("and stays dead", told(a)))
        a.send("client_command", mc.varint(0))
        rest(4)
        p.lock.chunks(a)
        a.send("player_loaded")
        rest(2)
        steps.append(("comes back", told(a)))
        put(x, y, z)
        p.console(f"fill {bx} {by} {bz} {bx} {by} {bz + 1} minecraft:air")
        p.console("kill @e[type=item]")
        p.console("kill @e[type=experience_orb]")
        p.console("time set noon")
        p.run(2)

    # ---------------------------------------------------------------- what a tick counts, and what it says of its health
    if wanted("stat_order"):
        steps = part("stat_order")
        for line in ("objectives add played minecraft.custom:minecraft.play_time", "objectives add hearts health",
                     "objectives setdisplay sidebar played", "objectives setdisplay list hearts"):
            p.console("scoreboard " + line)
        # Its play time is counted ahead of its health. (Both ahead of or behind set_health is not asked: this server tells the scores of a
        # tick together, as its loop ends - Game::tell_scoreboard -, and vanilla each as it is counted.)
        mark = len(a.score_packets)
        p.console(f"damage {a.name} 1 minecraft:generic")
        rest(2)
        came = [(packet["owner"], packet["objective"]) for name, packet in a.score_packets[mark:] if name == "set_score"]
        at = came.index((a.name, "hearts")) if (a.name, "hearts") in came else 0
        steps.append(("a hit, with both on display", {"around the score of its health": came[max(at - 1, 0):at + 2]}))
        for name in ("played", "hearts"):
            p.console(f"scoreboard objectives remove {name}")
        whole()

    # ---------------------------------------------------------------- two questions at once
    if wanted("stat_asked"):
        steps = part("stat_asked")
        mark = len(a.stat_packets)
        a.send_together(("client_command", mc.varint(1)), ("client_command", mc.varint(1)), ("client_command", mc.varint(1)))
        p.sync()
        steps.append(("three questions in one tick", {"answers": len(a.stat_packets) - mark, "of what": [sorted(s) for s in a.stat_packets[mark:]]}))
        go(x + 1, y, z)
        rest(4)
        steps.append(("nobody is told unasked", {"answers": len(a.stat_packets) - mark}))

    # ---------------------------------------------------------------- who leaves and comes back
    if wanted("stat_kept"):
        steps = out.setdefault("stat_kept", [])
        c = p.third("walker")
        steps.append(("one who is new", told(c)))
        px, py, pz = c.pos
        go(px + 2, py, pz, c=c)
        go(px + 2, py + 1, pz, False, c=c)
        go(px + 2, py, pz, c=c)
        steps.append(("walks two, and jumps", told(c)))
        p.gone(c)
        for time in ("once", "twice"):
            c = p.third("walker")
            steps.append((f"has left {time}", told(c)))     # (another client: what it is told is all there is)
            p.gone(c)

    # ---------------------------------------------------------------- another dimension
    if wanted("stat_crossing"):
        steps = part("stat_crossing")
        mode("creative")
        go(x + 1, y, z)
        for what, line in (("the nether", "execute in minecraft:the_nether run tp @s 8.5 200 8.5"),
                           ("back again", f"execute in minecraft:overworld run tp @s {x!r} {y!r} {z!r}")):
            p.said(a, line)
            p.lock.chunks(a)
            a.send("player_loaded")
            rest(3)
            steps.append((f"goes to {what}", told(a)))
            go(a.pos[0] + 2, a.pos[1], a.pos[2])
            steps.append((f"{what}: two blocks", told(a)))

    mode("creative")
    return out
