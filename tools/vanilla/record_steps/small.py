# SPDX-License-Identifier: GPL-3.0-or-later
"""/tag, /enchant, /random, /spreadplayers, /fetchprofile, /stopwatch (docs/conventions/commands.md): every way of writing each, with
its errors, and what comes of it. What is drawn - a number, a place - is told by what it may be; a sequence that is begun from a salt
alone gives the same numbers on both servers. Nobody asks Mojang for anything here: of /fetchprofile it is what a player that stands
there has, and what is refused before anybody is asked."""
import mcproto as mc

PARTS = {"small_tag", "small_enchant", "small_random", "small_spread", "small_profile", "small_stopwatch"}
STAYS = 'attributes:[{id:"minecraft:movement_speed",base:0d}],OnGround:1b'


def lines(p, out: list, *what: str, client=None) -> None:
    """What each of these lines is answered; one that comes again is another step."""
    for line in what:
        names = {name for name, _ in out}
        name = line
        while name in names:
            name += " (again)"
        out.append((name, {"said": p.said(client or p.a, line)}))


def tag(p) -> list:
    out: list = []
    for i, kind in ((5, "cow"), (8, "cow"), (11, "pig")):
        p.console(f"summon {kind} {p.w(i, 0, 3)} {{{STAYS},UUID:[I;-1,-2,-3,{i}],data:{{mine:1b}}}}")
    p.run(2)
    one, all_of_them = "@e[type=pig,nbt={data:{mine:1b}}]", "@e[nbt={data:{mine:1b}}]"
    lines(p, out, f"tag {one} list", f"tag {all_of_them} list", f"tag {one} remove red", f"tag {one} add red", f"tag {one} add red", f"tag {all_of_them} add red",
          f"tag {one} list", f"tag {one} add Blue", f"tag {one} add a.b-c+d_1", f"tag {all_of_them} list", f"tag {one} add no:word", f"tag {one} add",
          f"tag {all_of_them} remove red", f"tag {all_of_them} list", "tag @e[tag=Blue] list", "tag @e[tag=red] list", f"tag {one} remove Blue",
          "tag @s add me", "tag @a add us", "tag @a list", f"tag {p.b.name} list", "tag @a remove me", "tag @a remove us", "tag @a remove us", "tag @a list",
          "tag Nobody add x", "tag", "data get entity @e[type=pig,limit=1,nbt={data:{mine:1b}}] Tags")
    many = ",".join(f't{i}' for i in range(1024))
    p.console(f"summon chicken {p.w(5, 0, 6)} {{{STAYS},Tags:[{many}]}}")
    p.run(2)
    lines(p, out, "tag @e[tag=t1023] add more", "tag @e[tag=t1023] remove t0", "tag @e[tag=t1023] add more", "tag @e[tag=t1023] add more")
    lines(p, out, "tag @s list", client=p.b)
    p.console("kill @e[type=!player]")
    p.run(25)
    return out


def held(p) -> dict:
    return {"held": p.said(p.a, "data get entity @s SelectedItem")}


def enchant(p) -> list:
    out: list = []
    p.console(f"item replace entity {p.a.name} weapon with air")
    lines(p, out, "enchant @s sharpness", "enchant @s sharpness 6", "enchant @s sharpness -1", "enchant @s sharp", "enchant @s", "enchant Nobody sharpness")
    p.console(f"item replace entity {p.a.name} weapon with diamond_sword")
    for line in ("sharpness 3", "sharpness 5", "smite 1", "protection", "vanishing_curse", "mending 1", "unbreaking 0", "unbreaking", "looting 2"):
        lines(p, out, f"enchant @s {line}")
        out.append((f"...what is held after {line}", held(p)))
    p.console(f"item replace entity {p.a.name} weapon with enchanted_book")
    lines(p, out, "enchant @s mending")
    p.console(f'item replace entity {p.a.name} weapon with diamond_boots[custom_name="Boots"]')
    lines(p, out, "enchant @s sharpness 1", "enchant @s depth_strider 3", "enchant @s frost_walker", "enchant @s binding_curse")
    p.console(f'summon zombie {p.w(5, 0, 3)} {{{STAYS},Tags:[small],equipment:{{mainhand:{{id:"minecraft:iron_sword"}}}}}}')
    p.console(f"summon pig {p.w(8, 0, 3)} {{{STAYS},Tags:[small]}}")
    p.console(f'summon item {p.w(11, 0, 3)} {{Tags:[small],Age:-32768,Item:{{id:"minecraft:iron_sword"}}}}')
    p.run(2)
    lines(p, out, "enchant @e[tag=small,type=pig] looting", "enchant @e[tag=small,type=item] looting", "enchant @e[tag=small] looting 3", "enchant @e[tag=small] looting 3",
          "enchant @e[tag=small,type=zombie] looting 3", "enchant @e[tag=small,type=!zombie] looting", "data get entity @e[tag=small,type=zombie,limit=1] equipment")
    p.console(f"item replace entity {p.a.name} weapon with diamond_sword")
    p.console(f"item replace entity {p.b.name} weapon with diamond_sword")
    lines(p, out, "enchant @a fire_aspect 2", "enchant @a fire_aspect 2")
    lines(p, out, "enchant @s mending", client=p.b)
    p.console("clear @a")
    p.console("kill @e[type=!player]")
    p.run(25)
    return out


def number(said: list) -> int | None:
    """The one number that was drawn, taken out of the answer."""
    (m,) = said
    if not isinstance(m, dict) or m.get("translate") not in ("commands.random.sample.success", "commands.random.roll"):
        return None
    at = 0 if m["translate"].endswith("success") else 1
    n, m["with"][at] = m["with"][at], "<drawn>"
    return n


def random(p) -> list:
    out: list = []
    p.said(p.a, "random reset *")
    for line in ("value 1..6", "value 5..6", "value -5..-4", "value 3..", "value ..-3", "value 1", "value 0..", "value ..", "value 6..1", "value 1.5", "value 1..x", "value",
                 "roll 1..6", "roll 9", "roll -2147483648..2147483647"):
        said = p.said(p.a, "random " + line)
        drawn = number(said) if len(said) == 1 else None
        low, high = {"value 1..6": (1, 6), "roll 1..6": (1, 6), "value 5..6": (5, 6), "value -5..-4": (-5, -4), "value 3..": (3, 2**31 - 1), "value ..-3": (-2**31, -3)}.get(line, (0, 0))
        out.append((f"random {line}", {"said": said, "within": drawn is None or low <= drawn <= high}))
    # (Without the world's seed, which is another on each server: from the salt and the name, or from the salt alone.)
    for how in ("reset small:a 7 false", "reset small:a 7 false false", "reset small:b -7 false true"):
        lines(p, out, "random " + how)
        name = how.split()[1]
        out.append((f"...what {name} gives after {how}", {"drawn": [p.said(p.a, f"random value 0..999 {name}") for _ in range(5)]}))
    lines(p, out, "random reset *", "random reset *", "random reset * 5 false", "random reset *")
    out.append(("...what small:c gives by new defaults", {"drawn": [p.said(p.a, f"random value 1..20 {name}") for name in ("small:c", "small:c", "d")]}))
    lines(p, out, "random value 5 small:e", "random reset *", "random reset * 0 true true", "random reset small:x", "random reset small:x 1 maybe", "random reset", "random reset A")
    for line in ("value 1..6", "roll 3..4", "value 1..6 a:b", "reset *", "reset a:b"):
        said = p.said(p.b, "random " + line)
        if len(said) == 1:
            number(said)
        out.append((f"no operator: random {line}", {"said": said}))
    p.said(p.a, "random reset *")
    return out


def spread(p) -> list:
    out: list = []
    x, y, z = p.at(8, 0, 8)
    for i in range(5):
        p.console(f"summon armor_stand {p.w(3 + i, 0, 3)} {{Tags:[small],UUID:[I;-1,-2,-3,{i}]}}")
    p.run(2)

    def places() -> list:
        """Where they stand, asked one by one."""
        at = []
        for i in range(5):
            said = p.said(p.a, f"data get entity ffffffff-ffff-fffe-ffff-fffd{i:08x} Pos")
            text = "".join(words(w) for w in said[0]["with"][1:])
            at.append(tuple(float(v.strip(" d[]")) for v in text.split(",")))
        return at

    def words(v) -> str:
        return v if isinstance(v, str) else str(v.get("text", "")) + "".join(words(w) for w in v.get("extra", [])) if isinstance(v, dict) else str(v)

    def played(name: str, line: str, apart: float, reach: float, ground: int) -> None:
        said = p.said(p.a, "spreadplayers " + line)
        facts = {}
        if len(said) == 1 and isinstance(said[0], dict) and str(said[0].get("translate", "")).startswith("commands.spreadplayers.success"):
            distance, said[0]["with"][3] = said[0]["with"][3], "<distance>"
            facts["as far apart as asked, on the average"] = distance == "Infinity" or float(distance) >= apart
            facts["distance is"] = distance if distance in ("Infinity", "0.00") else "a number"
            at = places()
            facts["in the middle of blocks"] = all(v % 1 == 0.5 for px, _, pz in at for v in (px, pz))
            facts["within reach"] = all(abs(px - x) <= reach + 1 and abs(pz - z) <= reach + 1 for px, _, pz in at)
            facts["on the ground"] = {py - y for _, py, _ in at} == {ground}
            facts["places"] = len(set(at))
        elif len(said) == 1:
            for m in said[0].get("extra", []):          # (how near the nearest came in the last round is chance)
                if isinstance(m, dict) and str(m.get("translate", "")).startswith("commands.spreadplayers.failed") and len(m["with"]) == 4:
                    m["with"][3] = "<distance>"
        out.append((name, {"said": said, **facts}))
    those = "@e[tag=small]"
    played("five of them", f"{x} {z} 3 12 false {those}", 3, 12, 0)
    played("as a team", f"{x} {z} 3 12 true {those}", 3, 12, 0)
    played("no distance", f"{x} {z} 0 5 false {those}", 0, 5, 0)
    p.console(f"fill {p.w(-6, 9, -6)} {p.w(22, 9, 22)} stone")
    played("on a roof", f"{x} {z} 1 10 false {those}", 1, 10, 10)
    played("under it", f"{x} {z} 1 10 under {y + 9} false {those}", 1, 10, 0)
    played("...as a team", f"{x} {z} 1 10 under {y + 9} true {those}", 1, 10, 0)
    played("too low for any ground", f"{x} {z} 1 10 under {y - 1} false {those}", 1, 10, 0)
    played("below the world", f"{x} {z} 1 10 under -65 false {those}", 1, 10, 0)
    played("too many", f"{x} {z} 9 1 false {those}", 9, 1, 0)
    played("too many teams", f"{x} {z} 9 1 true {those}", 9, 1, 0)
    p.console(f"fill {p.w(-6, 9, -6)} {p.w(22, 9, 22)} air")
    lines(p, out, f"spreadplayers {x} {z} -1 5 false {those}", f"spreadplayers {x} {z} 1 0.5 false {those}", f"spreadplayers {x} {z} 1 5 maybe {those}",
          "spreadplayers 0 0 1 5 false @e[tag=nobody]", "spreadplayers 0 0 1 5 over 5 false @s", "spreadplayers")
    lines(p, out, "spreadplayers ~ ~ 0 1 false @s", client=p.b)
    p.console("kill @e[type=!player]")
    p.run(25)
    return out


def profile(p) -> list:
    out: list = []
    p.console(f"summon mannequin {p.w(5, 0, 3)} {{Tags:[small]}}")
    p.console(f"summon pig {p.w(8, 0, 3)} {{{STAYS},Tags:[small]}}")
    p.run(2)
    lines(p, out, "fetchprofile entity @s", f"fetchprofile entity {p.b.name}", "fetchprofile entity @e[tag=small,type=pig,limit=1]", "fetchprofile entity @e[tag=small,type=mannequin,limit=1]",
          "fetchprofile entity @e", "fetchprofile entity Nobody", "fetchprofile name", "fetchprofile name a name of many words", "fetchprofile name abcdefghijklmnopq",
          "fetchprofile id", "fetchprofile id Steve", "fetchprofile id 1-2-3-4", "fetchprofile id 069a79f444e94726a5befca90e38aaf5", "fetchprofile")
    lines(p, out, "fetchprofile entity @s", client=p.b)
    # A head in a text of anybody's: ObjectContents.
    for text in ('{player:{name:"Steve"}}', '{object:"player",player:"Steve",hat:false,color:"red"}', '{sprite:"item/apple"}', '{object:"atlas",atlas:"minecraft:blocks",sprite:"item/apple"}',
                 '{atlas:"minecraft:gui",sprite:"a:b",fallback:{text:"x",bold:true}}', '{player:{},fallback:"nobody"}', '{type:"object",sprite:"a:b",extra:["and more"]}',
                 '{object:"player",sprite:"a:b"}', '{object:"nothing",sprite:"a:b"}', '{sprite:5}', '{player:"a name that is too long"}', '{player:{id:[I;1,2,3,4],name:"Steve",properties:[{name:"a",value:"b"}]}}'):
        said = p.said(p.a, f"tellraw @s {text}")
        for m in said:          # (what the codec missed, in DataFixerUpper's words: of no component does this server repeat them)
            for of in m.get("extra", []) if isinstance(m, dict) else ():
                if isinstance(of, dict) and of.get("translate") == "argument.component.invalid":
                    of["with"] = ["<why>"]
        out.append((f"tellraw @s {text}", {"said": said}))
    p.console("kill @e[type=!player]")
    p.run(25)
    return out


def seconds(said: list) -> list:
    """An answer without how long it was: a number of seconds, which is a double."""
    for m in said:
        if isinstance(m, dict) and m.get("translate") == "commands.stopwatch.query":
            m["with"][1] = "a double" if isinstance(m["with"][1], str) and m["with"][1].endswith("d") else m["with"][1]
    return said


def stopwatch(p) -> list:
    out: list = []
    for line in ("query small:a", "create small:a", "create small:a", "create b", "query small:a", "query small:a 1000", "query small:a -0.5", "query small:a x", "restart small:a", "restart small:c",
                 "query b", "remove b", "remove b", "restart b", "create A", "create", "remove small:a", "query small:a", ""):
        said = seconds(p.said(p.a, ("stopwatch " + line).strip()))
        name = f"stopwatch {line}"
        while name in {step for step, _ in out}:
            name += " (again)"
        out.append((name, {"said": said}))
    lines(p, out, "stopwatch create small:b", client=p.b)
    return out


def record(p) -> dict:
    parts = {"small_tag": tag, "small_enchant": enchant, "small_random": random, "small_spread": spread, "small_profile": profile, "small_stopwatch": stopwatch}
    out = {}
    for part, play in parts.items():
        if not p.only or part in p.only:
            out[part] = play(p)
    return out
