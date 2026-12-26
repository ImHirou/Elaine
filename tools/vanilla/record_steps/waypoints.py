# SPDX-License-Identifier: GPL-3.0-or-later
"""The locator bar (docs/conventions/waypoints.md): who is told of whom, as what and when - near, out of view and far off, step by
step -, who hides from it, what the rule, a team and an icon do to it, mobs on it, another dimension, and every way of writing
/waypoint. `compare.py records_probe -k waypoints`.

What is compared of a step is each packet with its number to the last bit; where somebody is put far away, or comes into a level, only
what the client has in the end: vanilla tells of the view it had and of the view it has, one behind the other, and this server once a
tick (the convention, "Where this differs from vanilla")."""
import json
import struct

import mcproto as mc

PARTS = {"waypoints_command", "waypoints_kinds", "waypoints_hidden", "waypoints_mobs", "waypoints_teams", "waypoints_rule", "waypoints_dimension"}

STAYS = 'attributes:[{id:"minecraft:movement_speed",base:0d}]'
SNEAK = 0x20
TRANSMITS, RECEIVES = "minecraft:waypoint_transmit_range", "minecraft:waypoint_receive_range"


def record(p) -> dict:
    out: dict[str, list] = {part: p.steps(part) for part in PARTS}
    a, b = p.a, p.b

    def wants(part: str) -> bool:
        return not p.only or part in p.only

    def bar(c) -> dict:
        """What a client has on its bar, by whose it is."""
        return {uuid: (w["kind"], w["at"], w["color"], w["style"]) for uuid, w in c.waypoints.items()}

    marks = {}

    def quiet() -> None:
        for c in (a, b):
            marks[c.name] = len(c.waypoint_log)

    def news(ticks: int = 3) -> dict:
        """What either was told since this was asked last, some ticks from now."""
        p.run(ticks)
        said = {("told A" if c is a else "told B"): c.waypoint_log[marks[c.name]:] for c in (a, b)}
        quiet()
        return said

    def middle(dx: float, dy: float = 0.0, dz: float = 0.0) -> tuple:
        x, y, z = p.at(0, 0, 0)
        return x + dx + 0.5, y + dy, z + dz + 0.5

    def walks(c, at: tuple) -> None:
        c.send("move_player_pos", struct.pack(">dddB", *at, 1))
        c.pos = list(at)

    def put(c, at: tuple) -> None:
        """The console sends it there, and as a client does it says that it stands."""
        p.console("tp %s %s %s %s" % (c.name, *at))
        p.sync()
        c.send("move_player_pos", struct.pack(">dddB", *c.pos, 1))
        p.run(3)

    def as_begun() -> None:
        put(a, middle(-2))
        put(b, middle(-2))
        p.console("kill @e[type=!player]")
        p.run(22)
        quiet()

    def pig(name: str, at: tuple, more: str = "") -> str:
        p.console("summon pig %s %s %s {Tags:[%s],PersistenceRequired:1b,Silent:1b%s}" % (*at, name, more or "," + STAYS))
        p.run(3)
        return f"@e[tag={name},limit=1]"

    # ---------------------------------------------------------------- /waypoint
    if wants("waypoints_command"):
        steps = out["waypoints_command"]
        as_begun()
        names: set = set()

        def played(client, *lines: str) -> None:
            for line in lines:
                said = p.said(client, line)
                name = line.replace(a.name, "A").replace(b.name, "B")
                while name in names:
                    name += " (again)"
                names.add(name)
                steps.append((name, {"said": said} | news(1)))
        w, bob = "waypoint ", f"waypoint modify {b.name} "
        # (Two on a list stand in the order of a hash set, of numbers that no two servers give alike.)
        (said,) = p.said(a, "waypoint list")
        listed = said["with"][2]["extra"]
        steps.append(("list, of two", {"of": said["with"][:2], "names": sorted(map(json.dumps, listed[::2])), "between": listed[1::2]}))
        played(a, "execute in minecraft:the_nether run waypoint list", "waypoint", w + "modify", bob.strip(), bob + "color", bob + "style",
               bob + "color red", bob + "color red", bob + "color black", bob + "color reds", bob + "color 5", bob + "color hex", bob + "color hex F00",
               bob + "color hex 0a4c7F", bob + "color hex 12", bob + "color hex 1234567", bob + "color hex 12G", bob + "color hex 123x56",
               bob + "color hex -12", bob + "color hex +1-1+F", bob + "color hex -00", bob + "color hex #FFFFFF", bob + "color reset", bob + "color reset",
               bob + "style set bowtie", bob + "style set minecraft:bowtie", bob + "style set some:thing/else", bob + "style set Bad", bob + "style set",
               bob + "color hex 00ff00", bob + "style reset", bob + "style reset", bob + "style set default", bob + "color reset",
               w + "modify @a color red", w + "modify @e[type=minecraft:cow] color red", w + "modify nobody_of_that_name color red",
               w + "modify @s color gold", w + "modify @s color reset", w + "list 1")
        p.console("summon item %s %s %s {Tags:[i],PickupDelay:32767s,Item:{id:\"minecraft:stone\",count:1}}" % middle(3))
        p.run(2)
        played(a, w + "modify @e[tag=i,limit=1] color red")
        played(b, w + "list", bob + "color red")
        played(a, bob + "color hex 102030", bob + "style set bowtie", f"data get entity {b.name} locator_bar_icon", bob + "style reset",
               f"data get entity {b.name} locator_bar_icon", bob + "color reset", f"data get entity {b.name} locator_bar_icon")
        as_begun()

    # ---------------------------------------------------------------- a block, a chunk, a way
    if wants("waypoints_kinds"):
        steps = out["waypoints_kinds"]
        as_begun()
        x, y, z = middle(-2)
        # (Whom nothing holds up falls by the server's own reckoning in each of its ticks and is put back, and vanilla tells of both:
        # the convention, "What only passes within a tick is not told". Who flies stays.)
        b.send("player_abilities", b"\x02")
        for name, at in (("within the block", (x + 0.3, y, z + 0.3)), ("a block east", (x + 1, y, z)), ("...and back", (x, y, z)), ("two at once", (x + 2, y, z)),
                         ("round a corner", (x + 3, y, z + 1)), ("up", (x + 3, y + 1, z + 1)), ("up and on", (x + 4, y + 2, z + 1)), ("nowhere", (x + 4, y + 2, z + 1)),
                         ("down", (x + 4, y, z + 1))):
            walks(b, at)
            steps.append((name, news()))
        b.send("player_abilities", b"\x00")
        p.sync()
        for far in (30, 48, 60, 100, 200, 331, 332, 333, 340):
            put(b, middle(far))
            steps.append((f"{far} blocks off", {"A": bar(a), "B": bar(b)}))
            quiet()
        for name, east, south in (("three blocks aside", 340, 3), ("a little more", 340, 3.1), ("back by as much", 340, 0.2), ("and a little more", 340, 0.1),
                                  ("nearer", 337, 0.1)):
            walks(b, middle(east, 0, south))
            steps.append((f"far off: {name}", news()))
        put(b, middle(0, 0, -400))      # (behind it an angle goes over from half a turn to minus that)
        quiet()
        for dx in (0.4, -0.4, 0.1, -1.7, -2.3, -1.9):
            walks(b, middle(dx, 0, -400))
            steps.append((f"far north, {dx} east", news()))
        # The chunk of who comes into view is told once more as a chunk, and is a block with the next step.
        put(b, middle(180))
        quiet()
        for step in range(40):
            walks(b, middle(180 - 4 * step))
            told = news(2)
            if told["told A"] or told["told B"]:
                steps.append((f"coming, step {step}", {"A": bar(a), "B": bar(b)}))
        put(b, middle(-2, 350))         # (over the clouds: really far, and in view)
        steps.append(("three hundred and fifty up", {"A": bar(a), "B": bar(b)}))
        as_begun()

    # ---------------------------------------------------------------- who hides
    if wants("waypoints_hidden"):
        steps = out["waypoints_hidden"]
        as_begun()
        for name, does in (("crouches", lambda: b.send("player_input", bytes([SNEAK]))), ("stands up", lambda: b.send("player_input", bytes([0]))),
                           ("wears a pumpkin", lambda: p.console(f"item replace entity {b.name} armor.head with carved_pumpkin")),
                           ("...takes it off", lambda: p.console(f"item replace entity {b.name} armor.head with air")),
                           ("wears a head", lambda: p.console(f"item replace entity {b.name} armor.head with creeper_head")),
                           ("...holds it", lambda: (p.console(f"item replace entity {b.name} armor.head with air"),
                                                    p.console(f"item replace entity {b.name} weapon.mainhand with creeper_head"))),
                           ("...holds nothing", lambda: p.console(f"clear {b.name}")),
                           ("is invisible", lambda: p.console(f"effect give {b.name} invisibility 100 0 true")),
                           ("is seen", lambda: p.console(f"effect clear {b.name}"))):
            does()
            steps.append((name, news(4)))
        for value in ("5", "0", "60000000"):
            p.console(f"attribute {b.name} {TRANSMITS} base set {value}")
            steps.append((f"is transmitted {value} blocks", news()))
            walks(b, middle(2.4))
            steps.append((f"...from closer than five ({value})", news()))
            walks(b, middle(3))
            steps.append((f"...from five ({value})", news()))
            walks(b, middle(-2))
            news()
        for value in ("5", "0"):
            p.console(f"attribute {a.name} {RECEIVES} base set {value}")
            steps.append((f"receives {value} blocks", news()))
            walks(b, middle(3))
            steps.append((f"...somebody at five ({value})", news()))
            walks(b, middle(-2))
            steps.append((f"...somebody at none ({value})", news()))
        p.console(f"attribute {a.name} {RECEIVES} base reset")
        steps.append(("receives as before", news()))
        p.console(f"attribute {a.name} {TRANSMITS} modifier add some:thing 1 add_value")
        steps.append(("a modifier that changes nothing is news too", news()))
        p.console(f"attribute {a.name} {TRANSMITS} modifier remove some:thing")
        steps.append(("...and so is that it is gone", news()))
        for who, mode in ((b, "spectator"), (a, "spectator"), (b, "creative"), (a, "creative")):
            p.console(f"gamemode {mode} {who.name}")
            p.run(2)
            walks(b, middle(-1))
            walks(a, middle(-3))
            p.run(3)
            steps.append((f"{'A' if who is a else 'B'} is {mode}", {"A": bar(a), "B": bar(b)}))
            walks(b, middle(-2))
            walks(a, middle(-2))
            p.run(3)
            quiet()
        as_begun()

    # ---------------------------------------------------------------- mobs
    if wants("waypoints_mobs"):
        steps = out["waypoints_mobs"]
        as_begun()
        one = pig("one", middle(3))
        steps.append(("a pig", news()))
        steps.append(("a pig that is painted", {"said": p.said(a, f"waypoint modify {one} color red")} | news()))
        steps.append(("...is on the list", {"how many": [m["with"][:2] for m in p.said(a, "waypoint list")]}))
        p.console(f"attribute {one} {TRANSMITS} base set 50")
        steps.append(("...and says where it is", news()))
        for name, at in (("a block on", middle(4)), ("and far", middle(20)), ("out of its range", middle(49.5)), ("and back", middle(3))):
            p.console("tp %s %s %s %s" % (one, *at))
            steps.append((f"a pig goes: {name}", news(4)))
        p.console(f"ride {b.name} mount {one}")
        p.run(3)
        steps.append(("B sits on it", {"A": bar(a), "B": bar(b)}))
        p.console(f"ride {b.name} dismount")
        p.run(3)
        put(b, middle(-2))
        steps.append(("B is off it", {"A": bar(a), "B": bar(b)}))
        quiet()
        p.console(f"kill {one}")
        steps.append(("it is dead", news(25)))
        for name, icon in (("a style", '{style:"bowtie"}'), ("a style and a colour", '{style:"minecraft:bowtie",color:255}'), ("a colour alone", "{color:255}"),
                           ("a colour of three", '{style:"default",color:[1f,0.5f,0f]}'), ("a colour of two", '{style:"bowtie",color:[1f,0.5f]}'),
                           ("a colour that is a word", '{style:"bowtie",color:"red"}'), ("a style that is none", '{style:"No Good",color:255}'),
                           ("a float of a colour", '{style:"default",color:65280.7d}'), ("no compound", '"bowtie"')):
            tag = "t" + str(len(steps))
            made = pig(tag, middle(5), f',locator_bar_icon:{icon},attributes:[{{id:"minecraft:movement_speed",base:0d}},{{id:"{TRANSMITS}",base:100d}}]')
            steps.append((f"a pig is made with {name}", {"kept": p.said(a, f"data get entity {made} locator_bar_icon")} | news()))
            p.console(f"kill {made}")
            news(25)
        as_begun()

    # ---------------------------------------------------------------- the rule, teams, another dimension
    if wants("waypoints_rule"):
        steps = out["waypoints_rule"]
        as_begun()
        for line in ("gamerule locator_bar", "gamerule locator_bar false", "gamerule locator_bar false", "gamerule locator_bar true", "gamerule locator_bar true",
                     "gamerule locator_bar 1"):
            name = line + (" (again)" if any(line == n for n, _ in steps) else "")
            steps.append((name, {"said": p.said(a, line)} | news()))
        p.console("gamerule locator_bar false")
        walks(b, middle(0))
        steps.append(("a step while it is off", news()))
        p.console("gamerule locator_bar true")
        steps.append(("on again", news()))
        as_begun()

    if wants("waypoints_teams"):
        steps = out["waypoints_teams"]
        as_begun()
        for line in ("team add reds", "team modify reds color red", f"team join reds {b.name}", "team modify reds color black", "team modify reds color aqua",
                     "team modify reds friendlyFire false", "team modify reds displayName \"Others\"", f"waypoint modify {b.name} color white",
                     "team modify reds color blue", f"waypoint modify {b.name} color reset", f"team leave {b.name}", f"team join reds {b.name}", "team remove reds"):
            p.console(line)
            steps.append((line.replace(b.name, "B"), news()))
        # What is tame is of its owner's team, as that is by the time that somebody comes to know of it.
        owner = ",".join(map(str, struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(b.name)))))
        for line in ("team add reds", "team modify reds color red"):
            p.console(line)
        p.console("summon wolf %s %s %s {Tags:[w],Sitting:1b,Silent:1b,Owner:[I;%s],attributes:[{id:\"minecraft:movement_speed\",base:0d},{id:\"%s\",base:5d}]}"
                  % (*middle(0), owner, TRANSMITS))
        p.run(3)
        steps.append(("a wolf of B's", news()))
        for line in (f"team join reds {b.name}", "team modify reds color blue", f"team leave {b.name}"):
            p.console(line)
            steps.append((f"a wolf of B's: {line.replace(b.name, 'B')}", news()))
            walks(a, middle(-8))
            steps.append((f"...and A goes, after {line.replace(b.name, 'B')}", news()))
            walks(a, middle(-2))
            steps.append((f"...and comes back, after {line.replace(b.name, 'B')}", news()))
        p.console("team remove reds")
        as_begun()

    if wants("waypoints_dimension"):
        steps = out["waypoints_dimension"]
        as_begun()
        p.console(f"waypoint modify {b.name} style set bowtie")
        quiet()
        x, _, z = p.at(0, 0, 0)

        def crosses(c, to: str, y: int) -> None:
            p.console(f"execute in minecraft:{to} run fill {x} {y - 1} {z} {x} {y - 1} {z} stone")
            p.console(f"execute in minecraft:{to} run tp {c.name} {x + 0.5} {y} {z + 0.5}")
            for _ in range(10):
                p.run(2)
            c.send("move_player_pos", struct.pack(">dddB", *c.pos, 1))
            p.run(3)
        crosses(b, "the_nether", 80)
        steps.append(("B is in the nether", {"A": bar(a), "B": bar(b)}))
        crosses(a, "the_nether", 80)
        steps.append(("and A", {"A": bar(a), "B": bar(b)}))
        crosses(a, "overworld", p.at(0, 0, 0)[1])
        crosses(b, "overworld", p.at(0, 0, 0)[1])
        steps.append(("both are back", {"A": bar(a), "B": bar(b)}))
        p.console(f"waypoint modify {b.name} style reset")
        quiet()
        p.console(f"kill {b.name}")
        steps.append(("B dies", news(25)))
        b.send("client_command", mc.varint(0))
        for _ in range(5):
            p.run(2)
        steps.append(("and comes back", {"A": [v[0] for v in bar(a).values()], "B": [v[0] for v in bar(b).values()]}))
        as_begun()
    return {part: steps for part, steps in out.items() if wants(part)}
