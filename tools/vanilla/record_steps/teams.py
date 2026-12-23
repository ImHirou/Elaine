# SPDX-License-Identifier: GPL-3.0-or-later
"""Teams (docs/conventions/records.md, "Teams"): what /team answers and what everybody is told of it, how a member is named in every kind
of message, whom a team spares, who pushes whom, who hears of a death."""
import struct

import mcproto as mc

PARTS = {"team_command", "team_members", "team_names", "team_fire", "team_push", "team_deaths"}
STAYS = 'attributes:[{id:"minecraft:movement_speed",base:0d}],OnGround:1b'


def words(v) -> str:
    """Component.getString of literal text."""
    if isinstance(v, str):
        return v
    return str(v.get("text", "")) + "".join(words(x) for x in v.get("extra", [])) if isinstance(v, dict) else str(v)


def sent(p, mark: int) -> list:
    """The packets of teams the one who is no operator was sent since."""
    return [fields for name, fields in p.b.score_packets[mark:] if name == "set_player_team"]


def played(p, out: list, lines) -> None:
    """Each line of /team, what the operator is answered, and what the other one is sent."""
    for line in lines:
        mark = len(p.b.score_packets)
        said = p.said(p.a, "team " + line)
        out.append((line if line not in {name for name, _ in out} else line + " (again)", {"said": said, "sent": sent(p, mark)}))


def command(p) -> list:
    out: list = []
    played(p, out, ("list", "add reds", "add reds", 'add blues {text:"The Blues",color:"aqua",italic:true}', "add bad name", "add", "list", "list reds",
                    "list nobody", "list Reds"))
    for line in ('displayName "Reds"', 'displayName "Reds"', 'displayName {text:"Reds",bold:true}', "displayName {", "color red", "color red", "color Red",
                 "color none", "color reset", "color reset", "color black", "friendlyFire true", "friendlyFire false", "friendlyFire false", "friendlyFire maybe",
                 "seeFriendlyInvisibles true", "seeFriendlyInvisibles false", "seeFriendlyInvisibles false",
                 *(f"{option} {value}" for option in ("nametagVisibility", "deathMessageVisibility")
                   for value in ("always", "never", "hideForOtherTeams", "hideForOwnTeam", "always")),
                 "nametagVisibility sometimes", *(f"collisionRule {value}" for value in ("always", "never", "pushOtherTeams", "pushOwnTeam", "always")),
                 'prefix {text:"[",color:"blue"}', 'suffix "]"', 'suffix "]"', 'prefix ""'):
        played(p, out, (f"modify reds {line}",))
    played(p, out, ("modify nobody color red", "list", "remove reds", "remove reds", "empty blues", "remove blues", "list"))
    out.append(("one who is no operator", {"said": p.said(p.b, "team list")}))
    return out


def members(p) -> list:
    out: list = []
    a, b = p.a.name, p.b.name
    p.console("team add reds")
    p.console("team modify reds color red")
    p.console("team add blues")
    # (Whose names begin with an f on either server: a list of a team goes by the letters.)
    p.console(f"summon cow {p.w(5, 0, 3)} {{{STAYS},Tags:[teams],UUID:[I;-1,-2,-3,0]}}")
    p.console(f"summon cow {p.w(8, 0, 3)} {{{STAYS},Tags:[teams],UUID:[I;-1,-2,-3,1]}}")
    p.run(2)
    played(p, out, ("join reds", "join nobody", f"join reds {b}", f"join reds {b}", f"join blues {b}", "join blues #fake", "join blues Somebody", "join reds *",
                    "join blues @e[tag=teams,limit=1,sort=nearest]", "join blues @e[tag=none_has_it]", "list blues", "list reds", "leave #fake", "leave #fake",
                    f"leave {b}", "join blues @a", "leave @a", "leave @e[tag=teams]", "empty blues", "empty blues", "list blues"))
    # Whoever dies for good is of no team, a player is still.
    p.console("team join reds @e[tag=teams]")
    p.sync()
    mark = len(p.b.score_packets)
    p.console("kill @e[tag=teams]")
    p.run(10)
    out.append(("two cows lie dying", {"sent": sent(p, mark)}))
    p.run(15)
    out.append(("...and are gone", {"sent": sorted(sent(p, mark), key=str), "members": len(p.b.teams["reds"]["members"])}))
    # What is made with a tag that names one.
    mark = len(p.b.score_packets)
    out.append(("a cow whose tag names a team", {"said": p.said(p.a, f"summon cow {p.w(5, 0, 3)} {{{STAYS},Tags:[teams],Team:reds}}"), "sent": sent(p, mark)}))
    out.append(("...one there is none of", {"said": p.said(p.a, f"summon cow {p.w(8, 0, 3)} {{{STAYS},Tags:[teams],Team:nobody}}")}))
    out.append(("what it saves", {"said": p.said(p.a, "data get entity @e[tag=teams,limit=1] Team")}))
    # Whom a selector finds by its team.
    for which in ("team=reds", "team=!reds", "team=", "team=!", "team=Reds", "team=reds,team=!blues", "team=reds,team=blues"):
        out.append((f"@e[{which}]", {"said": p.said(p.a, f"rotate @e[tag=teams,limit=1,sort=nearest,{which}] 0 0")}))
    # Of a slime the parts are, of a pig that is struck what it becomes.
    p.console("kill @e[tag=teams]")
    p.run(25)
    p.console(f"summon slime {p.w(6, 0, 3)} {{Size:1,NoAI:1b,Tags:[teams],Team:reds}}")
    p.console("kill @e[type=slime]")
    p.run(25)
    count = len(p.b.teams["reds"]["members"]) - (p.a.name in p.b.teams["reds"]["members"])
    out.append(("the parts of a slime", {"as many as there may be": count in (2, 3, 4)}))
    p.console("kill @e[type=slime]")
    p.run(25)
    mark = len(p.b.score_packets)
    p.console(f"summon pig {p.w(6, 0, 3)} {{{STAYS},Tags:[teams],Team:reds}}")
    p.console(f"summon lightning_bolt {p.w(6, 0, 3)}")
    p.run(6)
    out.append(("a pig that is struck", {"sent": sent(p, mark)}))
    p.console("kill @e[type=!player]")
    p.run(25)
    return out


def names(p) -> list:
    out: list = []
    a, b = p.a, p.b
    x, y, z = p.at(4, 0, 3)
    p.console(f'summon cow {x} {y} {z} {{{STAYS},Tags:[teams]}}')
    p.console(f'summon pig {x + 3} {y} {z} {{{STAYS},Tags:[teams],CustomName:{{text:"Ham",color:"green"}}}}')
    owner = "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(b.name)))
    p.console(f'summon wolf {x + 6} {y} {z} {{{STAYS},Tags:[teams],Sitting:1b,Owner:{owner}}}')
    p.run(2)

    def heard(client, line: str) -> dict:
        """What both have in their chat of it, whatever kind of message it is."""
        marks = [len(c.chat) for c in (a, b)]
        client.send("chat_command", mc.mc_str(line))
        for _ in range(3):
            p.sync()
        return {who: [entry[:2] for entry in c.chat[mark:]] for who, c, mark in zip("ab", (a, b), marks)}

    for of, lines in (("nobody's team", ()), ("a team with nothing", ("add reds", f"join reds {b.name}", "join reds @e[tag=teams,type=!wolf]")),
                      ("...with a colour", ("modify reds color gold",)),
                      ("...and what goes before and behind", ('modify reds prefix {text:"<",color:"red"}', 'modify reds suffix {text:">",bold:true}'))):
        for line in lines:
            p.console("team " + line)
        for line in ("me waves", f"msg {a.name} psst", "teammsg psst"):
            out.append((f"{of}: /{line.split()[0]}", heard(b, line)))
        for line in (f"msg {b.name} psst", "say to @a", "list", f"rotate {b.name} 0 0", "rotate @e[tag=teams,type=cow,limit=1] 0 0",
                     "rotate @e[tag=teams,type=pig,limit=1] 0 0", "rotate @e[tag=teams,type=wolf,limit=1] 0 0", "rotate @e[name=Ham,limit=1] 0 0"):
            out.append((f"{of}: /{line.split()[0]} {line.split()[1] if ' ' in line else ''}".replace(b.name, "him"), heard(a, line)))
    # Who comes and who goes.
    marks = [len(c.chat) for c in (a, b)]
    c = p.third("member")
    p.console(f"team join reds {c.name}")
    p.sync()
    p.gone(c)
    c = p.third("member")
    p.sync()
    p.gone(c)
    out.append(("one who comes and goes", {who: [e[1] for e in x.chat[mark:] if "multiplayer.player" in str(e[1])] for who, x, mark in zip("ab", (a, b), marks)}))
    # The operator is of one too: her words to the team, whom there is to read them.
    p.console(f"team join reds {a.name}")
    out.append(("/teammsg, to somebody", heard(a, "teammsg psst")))
    p.console(f"team leave {b.name}")
    out.append(("/teammsg, to nobody", heard(a, "teammsg psst")))
    p.console("kill @e[tag=teams]")
    p.run(25)
    return out


def fire(p) -> list:
    out: list = []
    a, b = p.a.name, p.b.name
    for name in (a, b):
        p.console(f"gamemode survival {name}")
    for line in ("add reds", "add blues", f"join reds {a}", f"join reds {b}"):
        p.console("team " + line)

    def hits(name: str) -> None:
        """Is he hurt by her, she by herself, he by nobody? (Half a second after the last.)"""
        for what, line in (("he by her", f"damage {b} 0.5 minecraft:player_attack by {a}"), ("she by herself", f"damage {a} 0.5 minecraft:player_attack by {a}"),
                           ("he by nobody", f"damage {b} 0.5 minecraft:generic")):
            p.run(12)
            for _ in range(15):
                p.sync()
            out.append((f"{name}: {what}", {"said": p.said(p.a, line)}))

    hits("of one team")
    p.console("team modify reds friendlyFire false")
    hits("...that spares its own")
    # A TNT between them, whoever lit it, whatever it is of: whom does it hurt?
    p.console(f"fill {p.w(-7, -1, -5)} {p.w(5, -1, 5)} obsidian")
    owner = "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(a)))
    for what, more in (("nobody's", ""), ("hers", f",owner:{owner}"), ("nobody's, of their team", ",Team:reds")):
        for name in (a, b):
            p.console(f"effect give {name} minecraft:resistance 100 3")
            p.console(f"effect give {name} minecraft:instant_health 1 5")
        p.run(24)
        for _ in range(24):
            p.sync()
        mark = len(p.b.damage_events)
        p.console(f"summon tnt {p.w(0, 0, 0)} {{fuse:1{more}}}")
        p.run(2)
        for _ in range(3):
            p.sync()
        hurt = {e[0] for e in p.b.damage_events[mark:]}
        out.append((f"a TNT, {what}", {"hurts": [who for who, c in (("her", p.a), ("him", p.b)) if c.entity_id in hurt]}))
    for name in (a, b):
        p.console(f"effect clear {name}")
    p.console(f"fill {p.w(-7, -1, -5)} {p.w(5, -1, 5)} grass_block")
    p.console(f"team join blues {b}")
    hits("of two")
    p.console(f"team leave {b}")
    hits("he of none")
    for name in (a, b):
        p.console(f"effect give {name} minecraft:instant_health 1 5")
        p.console(f"gamemode creative {name}")
    return out


def push(p) -> list:
    out: list = []
    p.console("team add reds")
    p.console("team add blues")
    x, y, z = p.at(6, 0, 4)

    def place(tag: str) -> float:
        (said,) = p.said(p.a, f"data get entity @e[tag={tag},limit=1] Pos[0]")
        return float(words(said["with"][-1]).rstrip("d"))

    for rule in ("always", "never", "pushOtherTeams", "pushOwnTeam"):
        p.console(f"team modify reds collisionRule {rule}")
        for one, other in (("reds", "reds"), ("reds", "blues"), ("blues", "reds"), ("reds", ""), ("", "reds"), ("blues", "")):
            for tag, team, dx in (("one", one, 0.0), ("other", other, 0.1)):
                p.console(f"summon cow {x + dx} {y} {z} {{{STAYS},Tags:[{tag}]{team and f',Team:{team}'}}}")
            p.run(8)
            out.append((f"reds {rule}: {one or 'none'} and {other or 'none'}", {"apart": abs(place("other") - place("one")) > 0.3}))
            p.console("kill @e[type=cow]")
            p.run(22)
    return out


def deaths(p) -> list:
    out: list = []
    p.console("team add reds")
    p.console(f"team join reds {p.b.name}")
    for rule in ("always", "never", "hideForOtherTeams", "hideForOwnTeam"):
        p.console(f"team modify reds deathMessageVisibility {rule}")
        c = p.third(f"dies {rule}")
        p.console(f"team join reds {c.name}")
        p.sync()
        marks = [len(x.chat) for x in (p.a, p.b, c)]
        p.console(f"kill {c.name}")
        for _ in range(3):
            p.sync()
        out.append((rule, {who: [m for m in x.said(mark) if str(m.get("translate")).startswith("death.")]
                           for who, x, mark in zip(("of none", "of the team", "the dead"), (p.a, p.b, c), marks)}))
        p.gone(c)
    return out


def record(p) -> dict:
    out: dict = {}
    for part, play in (("team_command", command), ("team_members", members), ("team_names", names), ("team_fire", fire), ("team_push", push), ("team_deaths", deaths)):
        if not p.only or part in p.only:
            out[part] = play(p)
            p.clean()
    return out
