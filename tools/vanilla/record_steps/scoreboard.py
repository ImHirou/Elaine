# SPDX-License-Identifier: GPL-3.0-or-later
"""The scoreboard (docs/conventions/records.md, "The scoreboard"): every way of writing /scoreboard and /trigger, what is wrong with the
wrong ones, what is suggested, whom a client is told what of; what counts by itself; a score in a text; the option `scores`.

Of several set_score of one score that a line brings, the last is compared: vanilla sends one a write, this server one a line."""
import mcproto as mc

PARTS = {"objectives", "scores", "operations", "counted", "trigger", "score_texts", "score_words"}


def told(c, mark: int) -> list:
    """The packets of the scoreboard since, without the set_score that another of the same score follows."""
    packets = c.score_packets[mark:]
    out = []
    for i, (name, p) in enumerate(packets):
        if name == "set_score":
            later = [q for n, q in packets[i + 1:] if n == "set_score" and (q["owner"], q["objective"]) == (p["owner"], p["objective"])]
            if later:
                continue
        out.append((name, p))
    return out


def own_words(said):
    """Without what a codec says of what it could not read ("Failed to parse either ...", "Invalid color name: mauve"): this server
    says that it is none, in words of its own."""
    if isinstance(said, list):
        return [own_words(s) for s in said]
    if not isinstance(said, dict):
        return said
    invalid = said.get("translate") in ("argument.component.invalid", "argument.style.invalid")
    return {key: own_words(value) for key, value in said.items() if not (invalid and key == "with")}


def record(p) -> dict:
    parts = {part: p.steps(part) for part in PARTS}
    a, b = p.a, p.b
    named = {"{A}": a.name, "{B}": b.name}

    def real(line: str) -> str:
        for mark, name in named.items():
            line = line.replace(mark, name)
        return line

    def lines(part: str, *typed: str, by=None, before: str = "") -> None:
        """Each of these typed by Alice, or by `by`: what was said of it, and what both were told of the scoreboard."""
        for line in typed:
            marks = (len(a.score_packets), len(b.score_packets))
            said = own_words(p.said(by or a, real(line)))
            if line.startswith("scoreboard players list "):         # (the scores of one, in the order of vanilla's identity hashes)
                said = said[:1] + sorted(said[1:], key=repr)
            p.sync()
            name = before + line
            while name in {step for step, _ in parts[part]}:
                name += "'"
            parts[part].append((name, {"said": said, "A": told(a, marks[0]), "B": told(b, marks[1])}))

    def suggested(part: str, c, line: str) -> None:
        c.send("command_suggestion", mc.varint(5) + mc.mc_str(real(line)))
        r = c.wait("command_suggestions")
        r.varint()
        start, length = r.varint(), r.varint()
        words = [(r.str(), r.nbt() if r.bool() else None) for _ in range(r.varint())]
        # (There may be somebody else on the reference server, and nobody has these many names of statistics to read twice.)
        parts[part].append((f"suggested: {line}", {"start": start - len(real(line)) + len(line), "length": length, "words": words}))

    def has(part: str, step: str) -> None:
        parts[part].append((step, {"objectives": b.objectives, "shown": b.shown_objectives, "scores": b.scores}))

    def fresh() -> None:
        p.clean()
        p.console("scoreboard players reset *")
        p.sync()

    if wants(p, "objectives"):
        lines("objectives", "scoreboard objectives list", "scoreboard objectives add a dummy", "scoreboard objectives add a dummy", 'scoreboard objectives add b health {text:"B",color:"red"}',
              "scoreboard objectives add c minecraft.custom:minecraft.jump C", "scoreboard objectives add d trigger", "scoreboard objectives add e.x_y-z+1 teamkill.red", "scoreboard objectives list",
              "scoreboard objectives setdisplay sidebar", "scoreboard objectives setdisplay sidebar a", "scoreboard objectives setdisplay sidebar a", "scoreboard objectives setdisplay list a",
              "scoreboard objectives setdisplay sidebar b", "scoreboard objectives setdisplay below_name nothing", "scoreboard objectives setdisplay sidebar.team.gold b",
              "scoreboard objectives setdisplay sidebar", "scoreboard objectives modify b displayname B", "scoreboard objectives modify b displayname B", "scoreboard objectives modify b rendertype integer",
              "scoreboard objectives modify b rendertype integer", "scoreboard objectives modify b displayautoupdate true", "scoreboard objectives modify b displayautoupdate true",
              "scoreboard objectives modify b displayautoupdate false", "scoreboard objectives modify b numberformat", "scoreboard objectives modify b numberformat blank",
              'scoreboard objectives modify b numberformat fixed {text:"x",bold:true}', 'scoreboard objectives modify b numberformat styled {color:"gold",italic:true}', "scoreboard objectives modify b numberformat styled {}",
              "scoreboard objectives modify nothing displayname B", "scoreboard objectives remove b", "scoreboard objectives remove b", "scoreboard objectives remove a", "scoreboard objectives list")
        has("objectives", "what is left")
        fresh()

    if wants(p, "scores"):
        lines("scores", "scoreboard players list", "scoreboard objectives add x dummy", "scoreboard objectives add y dummy Y", "scoreboard objectives add hp health", "scoreboard objectives setdisplay sidebar x",
              "scoreboard players set {A} x 5", "scoreboard players set {A} x 5", "scoreboard players set @a x 6", "scoreboard players set #fake x 0", "scoreboard players set * x 3", "scoreboard players set {A} nothing 3",
              "scoreboard players set {A} hp 3", "scoreboard players set @e[type=cow] x 3", "scoreboard players add {A} x 4", "scoreboard players add @a x 0", "scoreboard players add {A} x -1",
              "scoreboard players remove {A} x 20", "scoreboard players set {A} x 2147483647", "scoreboard players add {A} x 1", "scoreboard players get {A} x", "scoreboard players get {A} y", "scoreboard players get @a x",
              "scoreboard players get * x", "scoreboard players set {A} y 8", "scoreboard players list {A}", "scoreboard players list #nobody", "scoreboard players list",
              'scoreboard players display name {A} x {text:"Me",color:"green"}', "scoreboard players display name @a x Both", "scoreboard players display name {A} x", "scoreboard players display numberformat {A} x blank",
              "scoreboard players display numberformat @a x fixed F", 'scoreboard players display numberformat {B} x styled {bold:true}', "scoreboard players display numberformat @a x",
              "scoreboard players enable {A} x", "scoreboard objectives setdisplay list y", "scoreboard players reset {A} x", "scoreboard players reset {A} x", "scoreboard players reset @a", "scoreboard players reset * x",
              "scoreboard players reset *", "scoreboard players set * x 1")
        lines("scores", f"summon pig {p.w(3, 0, 3)} {{NoAI:1b,CustomName:\"Pinky\",Tags:[\"p\"]}}", "scoreboard players set @e[tag=p] x 4", "scoreboard players set @e[tag=p] y 5", "scoreboard players list @e[tag=p,limit=1]",
              "scoreboard objectives modify y displayautoupdate true", "scoreboard players add @e[tag=p] y 1", "scoreboard players add {A} y 1", "kill @e[tag=p]",
              before="a pig: ")
        p.run(25)
        has("scores", "a pig that is dead has none")
        lines("scores", "scoreboard players set {A} x 5", "scoreboard players set {B} x 9", "scoreboard players set {A} y 1", "scoreboard players add @a[scores={x=6..}] y 100", "scoreboard players add @a[scores={x=5,y=1}] y 100",
              "scoreboard players add @a[scores={x=..100, y=0..},limit=1,sort=furthest] y 1000", "scoreboard players add @a[scores={}] y 1", "scoreboard players add @a[scores={nothing=1}] y 1",
              "scoreboard players add @a[scores={x=5..1}] y 1", "scoreboard players add @a[scores={x=1},scores={y=1}] y 1", "scoreboard players add @a[scores={x}] y 1", "scoreboard players add @a[scores={x=a}] y 1",
              before="by score: ")
        has("scores", "by score: what they have")
        late = p.third("late")
        parts["scores"].append(("one who joins", {"packets": told(late, 0)}))
        p.gone(late)
        fresh()

    if wants(p, "operations"):
        lines("operations", "scoreboard objectives add x dummy", "scoreboard objectives add y dummy", "scoreboard objectives add hp health", "scoreboard objectives setdisplay sidebar x", "scoreboard objectives setdisplay list y")
        for x, op, y in ((7, "=", 3), (7, "+=", 2147483647), (7, "-=", -2147483648), (65536, "*=", 65537), (-7, "/=", 2), (7, "/=", -2), (-2147483648, "/=", -1), (-7, "%=", 3), (7, "%=", -3), (-2147483648, "%=", -1),
                         (7, "<", 3), (7, ">", 3), (7, "><", 3), (7, "/=", 0), (7, "%=", 0)):
            p.console(f"scoreboard players set #a x {x}")
            p.console(f"scoreboard players set #b y {y}")
            p.sync()
            lines("operations", f"scoreboard players operation #a x {op} #b y", before=f"{x}, {y}: ")
        for who in ("{A} x 1", "{B} x 2", "{A} y 10", "{B} y 20"):
            p.console(real("scoreboard players set " + who))
        p.sync()
        lines("operations", "scoreboard players operation @a x += @a y", "scoreboard players operation {A} x += #new y", "scoreboard players get #new y", "scoreboard players operation * x = #new y",
              "scoreboard players operation {A} hp = {A} x", "scoreboard players operation {A} x = {A} hp", "scoreboard players operation {A} x >< {A} hp", "scoreboard players operation {A} x ? {A} y",
              "scoreboard players operation {A} x = {A} nothing", "scoreboard players operation {A} nothing = {A} x")
        fresh()

    if wants(p, "counted"):
        kinds = {"health": "list", "food": "sidebar", "armor": "below_name", "xp": "sidebar.team.red", "level": "sidebar.team.blue", "deathCount": "sidebar.team.gold", "playerKillCount": "sidebar.team.aqua",
                 "totalKillCount": "sidebar.team.gray", "teamkill.blue": "sidebar.team.white", "killedByTeam.red": "sidebar.team.black"}
        p.console(real("experience add {A} -10000 points"))                         # (what another part's animal was worth is a draw)
        for kind, slot in kinds.items():
            p.console(f"scoreboard objectives add {kind} {kind}")
            p.console(f"scoreboard objectives setdisplay {slot} {kind}")
        for line in ("team add reds", "team modify reds color red", "team add blues", "team modify blues color blue", "team join reds {A}", "team join blues {B}", "gamemode survival {B}", "gamerule minecraft:natural_health_regeneration false",
                     "gamerule minecraft:mob_drops false"):                  # (a pig's experience is one to three points)
            p.console(real(line))
        p.sync()
        has("counted", "nothing changed yet")

        def then(line: str) -> None:
            """...and what everybody has a while later: how a player's own ticks lie among a server's loops is no step's."""
            p.said(a, real(line))
            for _ in range(6):
                p.sync()
            has("counted", line)
        for line in ("damage {B} 3.5 minecraft:generic", "effect give {B} minecraft:absorption 100 0", "item replace entity {B} armor.chest with diamond_chestplate", "experience add {B} 100 points", "experience set {B} 3 levels",
                     f"summon pig {p.w(3, 0, 3)} {{NoAI:1b,Tags:[\"p\"]}}", "damage @e[tag=p,limit=1] 100 minecraft:player_attack by {A}"):
            then(line)
        p.run(25)
        has("counted", "the pig is gone")
        then("damage {B} 1000 minecraft:player_attack by {A}")
        b.send("client_command", mc.varint(0))
        for _ in range(6):
            p.sync()
        has("counted", "it is back")
        b.send("player_loaded")
        p.sync()
        then("kill {B}")
        b.send("client_command", mc.varint(0))
        for _ in range(6):
            p.sync()
        b.send("player_loaded")
        for line in ("gamemode creative {B}", "gamerule minecraft:natural_health_regeneration true", "gamerule minecraft:mob_drops true", f"tp {{B}} {p.w(-2, 0, 0)}"):
            p.console(real(line))
        p.sync()
        fresh()

    if wants(p, "trigger"):
        lines("trigger", "scoreboard objectives add t trigger", "scoreboard objectives add n dummy", "scoreboard objectives setdisplay sidebar t")
        lines("trigger", "trigger t", "trigger n", "trigger nothing", by=b)
        suggested("trigger", b, "/trigger ")
        suggested("trigger", a, "/scoreboard players enable {B} ")
        lines("trigger", "scoreboard players enable {B} n", "scoreboard players enable {B} t", "scoreboard players enable {B} t", "scoreboard players enable @a t", "scoreboard players enable * t")
        suggested("trigger", b, "/trigger t")
        suggested("trigger", b, "/trigger ")
        lines("trigger", "trigger t", "trigger t", by=b)
        for line in ("trigger t add 5", "trigger t set -5", "trigger t add 2147483647"):
            lines("trigger", "scoreboard players enable @a t")
            lines("trigger", line, by=b)
        lines("trigger", "scoreboard players enable {B} t", "scoreboard players set {B} t 9")
        lines("trigger", "trigger t add x", by=b)
        fresh()

    if wants(p, "score_texts"):
        for line in ("objectives add x dummy", "objectives add f dummy", 'objectives modify f numberformat styled {color:"red"}', "players set {A} x 3", "players set {B} x 4", "players set {A} f 5", "players set #blank x 6",
                     "players display numberformat #blank x blank", "players set #fixed x 7", 'players display numberformat #fixed x fixed {text:"seven",bold:true}'):
            p.console(real("scoreboard " + line))

        def text(component: str, to: str = "@a") -> None:
            mark = len(b.chat)
            said = own_words(p.said(a, real(f"tellraw {to} {component}")))
            p.sync()
            parts["score_texts"].append((f"to {to}: {component}", {"A": said, "B": b.said(mark)}))
        for of, objective in (("{A}", "x"), ("@s", "x"), ("@a[name={B}]", "x"), ("*", "x"), ("{A}", "f"), ("#blank", "x"), ("#fixed", "x"), ("nobody", "x"), ("{A}", "nothing"), ("@e[type=cow]", "x"), ("@a", "x"),
                              ("@p[", "x"), ("@p behind", "x"), ("", "x")):
            text(f'{{score:{{name:"{of}",objective:"{objective}"}}}}')
        for component in ('{score:{name:"{A}",objective:"f"},color:"blue",bold:true}', '{score:{name:"{A}",objective:"x"},extra:["!",{score:{name:"{B}",objective:"x"}}]}',
                          '{translate:"%s of %s",with:[{score:{name:"{A}",objective:"x"}},"a"]}', '{text:"t",hover_event:{action:"show_text",value:{score:{name:"{A}",objective:"x"}}}}',
                          '{type:"score",score:{name:"{A}",objective:"x"}}', '{score:{name:"{A}"}}', '{score:"{A}"}', '{text:"t",score:{name:"{A}",objective:"x"}}'):
            text(component)
        text('{score:{name:"@a",objective:"x"}}', "{B}")
        lines("score_texts", 'bossbar add a:b ["",{score:{name:"{A}",objective:"x"}}]', "bossbar list", 'bossbar set a:b name {score:{name:"@a",objective:"x"}}', "bossbar remove a:b",
              'scoreboard objectives add named dummy {score:{name:"{A}",objective:"x"}}', "scoreboard objectives list")
        for n, op in enumerate(("0b", "1b")):
            at = p.w(4 + n, 0, 4)
            lines("score_texts", f'setblock {at} oak_sign{{allow_op_features:{op},front_text:{{messages:[{{score:{{name:"{{A}}",objective:"x"}}}},{{score:{{name:"@a",objective:"x"}}}},"",""]}}}}', f"data get block {at} front_text",
                  before=f"a sign, {op}: ")
            p.console(f"setblock {at} air")
        fresh()

    if wants(p, "score_words"):
        lines("score_words", "scoreboard objectives add kills dummy", "scoreboard objectives add team_kills trigger", "scoreboard objectives add x nonsense", "scoreboard objectives add x minecraft.mined:minecraft.nothing",
              "scoreboard objectives add x minecraft.nothing:minecraft.stone", "scoreboard objectives add x minecraft.mined:Stone", "scoreboard objectives add x Mined:stone", "scoreboard objectives add x mined:stone",
              "scoreboard objectives add bad! dummy", "scoreboard objectives add y", "scoreboard objectives add y dummy {}", "scoreboard objectives setdisplay belowName kills", "scoreboard objectives setdisplay sidebar.team.mauve kills",
              "scoreboard objectives modify kills numberformat styled {color:\"mauve\"}", "scoreboard objectives modify kills numberformat styled 5", "scoreboard objectives modify kills numberformat fixed", "scoreboard objectives modify kills rendertype",
              "scoreboard players get @a kills", "scoreboard players get @e[type=cow,limit=1] kills", "scoreboard players get @x kills", "scoreboard players set 00000001-0000-0002-0000-000300000004 kills 1",
              "scoreboard players set A.name_nobody-has+and-a-long-one-too kills 1", "scoreboard players list")
        for line in ("/scoreboard players set @", "/scoreboard players set @e", "/scoreboard players set @e[", "/scoreboard players set @e[s", "/scoreboard players set @e[sort=", "/scoreboard players set @e[sort=f",
                     "/scoreboard players set @e[limit=5", "/scoreboard players set @s[li", "/scoreboard players set @a[gamemode=", "/scoreboard players set @a[gamemode=!c", "/scoreboard players set @e[type=!minecraft:pigl",
                     "/scoreboard players set {A} ", "/scoreboard players set {A} k", "/scoreboard players enable {A} ", "/scoreboard objectives add y teamkill.dark_", "/scoreboard objectives setdisplay s", "/scoreboard objectives setdisplay sidebar.team.y",
                     "/scoreboard players operation {A} kills ", "/scoreboard players operation {A} kills >", "/scoreboard objectives modify kills ", "/scoreboard objectives remove t"):
            suggested("score_words", a, line)
        fresh()
    return {part: rows for part, rows in parts.items() if rows}


def wants(p, part: str) -> bool:
    return not p.only or part in p.only
