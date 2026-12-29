# SPDX-License-Identifier: GPL-3.0-or-later
"""How a line is carried out (docs/conventions/command-execution.md): every part of /execute, each condition where it stands before a command and
where it is all there is, what `store` writes, what is said of a line that has forked and what is not, and the functions of a pack - with
their macros, what they return, and the two limits of a run.

Where a source stands is read off a marker that is put there by it: `run tp @e[tag=probe] ~ ~ ~ ~ ~`."""
import struct
import time

import mcproto as mc
from entity_probe import PATIENCE

PARTS = {"engine_moves", "engine_on", "engine_if", "engine_if_data", "engine_store", "engine_store_data", "engine_forks", "engine_far", "engine_names", "engine_wrong",
         "engine_functions", "engine_returns", "engine_macros", "engine_limits"}
STILL = "NoGravity:1b,NoAI:1b"


def ints(name: str) -> str:
    return "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name)))


def asked(p, out: list, lines, client=None) -> None:
    """Each line, and what is answered."""
    for line in lines:
        name = line
        while any(n == name for n, _ in out):
            name += " (again)"
        out.append((name, {"said": p.said(client or p.a, line)}))


def in_order(p, line: str) -> dict:
    """What a line says, and where among the packets of a bar it does: "said" for each message that is not about one of the console's lines."""
    from records_probe import of_console
    told, take = [], p.a.take

    def seen(name: str, r) -> bool:
        kept = len(p.a.chat)
        taken = take(name, r)
        if name == "boss_event":
            told.append(name)
        told.extend("said" for m in p.a.chat[kept:] if m[0] == "system" and not of_console(m[1]))
        return taken
    p.a.take = seen
    try:
        return {"said": p.said(p.a, line), "told": told}
    finally:
        del p.a.take


def spoken(p, line: str) -> dict:
    """What a line has somebody say who is no player: `/say` is another packet than an answer."""
    from records_probe import plain
    mark = len(p.a.chat)
    said = p.said(p.a, line)
    return {"said": said, "spoken": plain([m[1] for m in p.a.chat[mark:] if m[0] == "disguised"], p.names)}


def fresh(p) -> None:
    p.console("kill @e[type=!player]")
    p.run(25)


# ---------------------------------------------------------------------------- where a line is run

def moves(p) -> list:
    out = p.steps("engine_moves")
    x, y, z = p.at(3, 0, 3)
    p.console(f"tp {p.a.name} {x} {y} {z} 90 30")
    p.sync()
    p.console(f"summon marker {p.w(0, 0, 0)} {{Tags:[probe]}}")
    p.console(f"summon armor_stand {p.w(6, 1, 9)} {{Tags:[post],Rotation:[45f,10f],{STILL}}}")
    p.console(f"summon pig {p.w(1, 2, -4)} {{Tags:[post,pig],Rotation:[-120f,-20f],{STILL}}}")
    p.console(f"fill {p.w(12, 0, 0)} {p.w(12, 5, 0)} stone")
    p.console(f"setblock {p.w(12, 6, 0)} oak_leaves[persistent=true]")
    p.console(f"setblock {p.w(12, 7, 0)} tripwire")
    p.console("forceload add -1 -1 1 3")        # (the marker goes there, and is asked where it is: in a chunk that is there or not it would be found or not)
    p.run(2)
    column = f"{x + 9} {y} {z - 3}"
    for stages in ("at @s", "at @e[tag=pig]", "at @e[tag=post,sort=nearest]", "at @e[tag=nobody]", "positioned as @e[tag=pig]", "rotated as @e[tag=pig]",
                   "as @e[tag=pig]", "as @e[tag=pig] at @s", "as @e[tag=pig] positioned as @s", "as @e[tag=pig] rotated as @s", "positioned 1 -58 3",
                   "positioned 1.0 -58.5 3.25", "positioned ~1 ~2 ~-0.5", "positioned ^1 ^2 ^3", "rotated 0 0 positioned ^1 ^2 ^3", "rotated 10 ~5", "rotated ~-200 ~80",
                   "rotated 370 95", "positioned ~0.7 ~0.3 ~-0.4 align xyz", "positioned ~0.7 ~0.3 ~-0.4 align y", "positioned -0.5 -59.5 -0.5 align zx",
                   "anchored eyes positioned ^ ^ ^", "anchored eyes positioned ~ ~ ~ positioned ^ ^ ^2", "anchored feet positioned ^ ^ ^2",
                   "anchored eyes positioned as @s positioned ^ ^ ^", "as @e[tag=pig] at @s anchored eyes positioned ^ ^ ^1",
                   f"facing {x} {y} {z + 10}", f"facing {x + 5} {y + 5} {z}", "facing ~ ~ ~", "facing ~ ~3 ~", "facing ~ ~-3 ~", "anchored eyes facing ~ ~ ~4",
                   "facing entity @e[tag=pig] feet", "facing entity @e[tag=pig] eyes", "anchored eyes facing entity @e[tag=pig] eyes",
                   "facing entity @e[tag=nobody] feet", "facing entity @e[tag=post,sort=furthest] eyes", "in overworld",
                   *(f"positioned {column} positioned over {kind}" for kind in ("world_surface", "ocean_floor", "motion_blocking", "motion_blocking_no_leaves")),
                   "positioned over world_surface", "run", "positioned over world_surface run execute positioned ~ ~1 ~"):
        said = p.said(p.a, f"execute {stages} run tp @e[tag=probe] ~ ~ ~ ~ ~")
        out.append((stages, {"said": said, "at": p.said(p.a, "data get entity @e[tag=probe,limit=1] Pos"),
                             "turned": p.said(p.a, "data get entity @e[tag=probe,limit=1] Rotation")}))
    p.console("forceload remove -1 -1 1 3")
    # What it makes, and who runs the rest: the new one, where the line stood.
    for line in ("execute summon marker run data merge entity @s {Tags:[made]}", "execute summon pig run tag @s add made", "execute summon player run say no",
                 "execute summon marker positioned as @s run say it", "execute positioned ~2 ~ ~ rotated 33 44 summon armor_stand run tag @s add made"):
        out.append((line, {"said": p.said(p.a, line)}))
    asked(p, out, ("data get entity @e[tag=made,type=armor_stand,limit=1] Pos", "data get entity @e[tag=made,type=armor_stand,limit=1] Rotation",
                   "execute as @e[tag=pig] run say I am it", "execute as @e[tag=pig] run me too", "execute at @e[tag=pig] run say I am not",
                   "execute as @e[tag=post] run say each", "execute positioned 1000000 0 1000000 positioned over world_surface run say no"))
    fresh(p)
    return out


def on(p) -> list:
    out = p.steps("engine_on")
    me = ints(p.b.name)
    p.console(f"tag {p.b.name} add player_b")
    for line in (f"wolf {p.w(2, 0, 2)} {{Tags:[wolf],Owner:{me},Sitting:1b,{STILL}}}", f"pig {p.w(4, 0, 2)} {{Tags:[pig],{STILL},leash:{{UUID:{me}}}}}",
                 f"oak_boat {p.w(6, 0, 2)} {{Tags:[boat],Passengers:[{{id:cow,Tags:[cow],NoAI:1b}},{{id:pig,Tags:[second],NoAI:1b}}]}}",
                 f"horse {p.w(9, 0, 2)} {{Tags:[horse],Tame:1b,Owner:{me},{STILL},Passengers:[{{id:zombie,Tags:[rider],NoAI:1b,PersistenceRequired:1b}}]}}",
                 f"arrow {p.w(2, 9, 6)} {{Tags:[arrow],Owner:{me},NoGravity:1b}}", f"tnt {p.w(4, 0, 6)} {{Tags:[tnt],fuse:4000,owner:{me}}}",
                 f'item {p.w(6, 0, 6)} {{Tags:[item],Item:{{id:"minecraft:stone"}},Thrower:{me},PickupDelay:32767}}',
                 f"area_effect_cloud {p.w(8, 0, 6)} {{Tags:[cloud],Owner:{me},Duration:4000}}", f"snowball {p.w(10, 9, 6)} {{Tags:[ball],NoGravity:1b}}",
                 f"sheep {p.w(12, 0, 2)} {{Tags:[sheep],{STILL}}}", f"iron_golem {p.w(14, 0, 2)} {{Tags:[golem],{STILL}}}"):
        p.console("summon " + line)
    p.run(2)
    p.console(f"damage @e[tag=sheep,limit=1] 1 player_attack by {p.b.name}")
    p.run(1)
    for whose in ("owner", "leasher", "target", "attacker", "vehicle", "controller", "origin", "passengers"):
        for who in ("wolf", "pig", "boat", "cow", "horse", "rider", "arrow", "tnt", "item", "cloud", "ball", "sheep", "golem"):
            said = p.said(p.a, f"execute as @e[tag={who}] on {whose} run tag @s list")
            if said:
                out.append((f"{who} on {whose}", {"said": said}))
        out.append((f"a player on {whose}", {"said": p.said(p.a, f"execute on {whose} run tag @s list")}))
    asked(p, out, ("execute as @e[tag=cow] on vehicle on passengers run tag @s list", "execute as @e[tag=wolf] on owner on vehicle run say no",
                   "execute as @e[tag=arrow] on origin at @s run tag @s list"))
    fresh(p)
    # Who had it is no more, or is not here.
    p.console(f"tag {p.b.name} remove player_b")
    p.console(f"summon arrow {p.w(2, 9, 6)} {{Tags:[arrow],Owner:[I;1,2,3,4],NoGravity:1b}}")
    asked(p, out, ("execute as @e[tag=arrow] on origin run say no",))
    fresh(p)
    return out


# ---------------------------------------------------------------------------- what it asks

def both(p, out: list, conditions) -> None:
    """Each as `if` and as `unless`, by itself and in front of a command."""
    for what in conditions:
        for word in ("if", "unless"):
            out.append((f"{word} {what}", {"alone": p.said(p.a, f"execute {word} {what}"), "before": p.said(p.a, f"execute {word} {what} run say so")}))


def conditions(p) -> list:
    out = p.steps("engine_if")
    p.console("kill @e[type=item]")             # (how much an animal of the part before has left is a draw, and what of it is in A's hands is counted)
    p.console(f"clear {p.a.name}")
    chest, other = p.w(4, 0, 4), p.w(4, 0, 9)
    p.console(f"setblock {chest} chest[facing=east]{{Items:[{{Slot:2b,id:\"minecraft:diamond\",count:3}},{{Slot:3b,id:\"minecraft:stone\",count:5}}]}}")
    p.console(f"fill {p.w(6, 0, 3)} {p.w(8, 1, 5)} oak_stairs[facing=west]")
    p.console(f"fill {p.w(6, 0, 8)} {p.w(8, 1, 10)} oak_stairs[facing=west]")
    p.console(f"setblock {p.w(7, 1, 4)} air")
    for tag in ("one", "two", "two"):
        p.console(f"summon marker {p.w(2, 0, 2)} {{Tags:[{tag}]}}")
    p.console("scoreboard objectives add a dummy")
    p.console("scoreboard objectives add b dummy")
    for line in ("#x a 5", "#y b 7", "#z b 5", "#low a -2147483648"):
        p.console("scoreboard players set " + line)
    p.console("stopwatch create probe:watch")
    p.run(1)
    far = "3000000 0 3000000"
    both(p, out, (f"block {chest} chest", f"block {chest} chest[facing=east]", f"block {chest} chest[facing=west]", f"block {chest} #minecraft:guarded_by_piglins",
                  f'block {chest} chest{{Items:[{{Slot:2b}}]}}', f'block {chest} chest{{Items:[{{Slot:9b}}]}}', f"block {far} stone", "block ~ -3000 ~ stone",
                  "biome ~ ~ ~ plains", "biome ~ ~ ~ minecraft:desert", "biome ~ ~ ~ #minecraft:is_overworld", "biome ~ ~ ~ #minecraft:is_ocean", f"biome {far} plains",
                  "loaded ~ ~ ~", f"loaded {far}", "loaded ~ -3000 ~", "dimension overworld", "dimension the_nether", "dimension probe:nowhere",
                  "score #x a matches 5", "score #x a matches ..4", "score #x a matches 5..", "score #low a matches ..-1", "score #none a matches 0", "score #x none matches 5",
                  *(f"score #x a {op} {who} b" for op in ("=", "<", "<=", ">", ">=") for who in ("#y", "#z")), "score #x a = #none b", "score #none a = #y b",
                  "score @e[tag=two] a = #x a", "score @e[tag=nobody] a matches 1", "score * a matches 5",
                  "entity @s", "entity @e[tag=one]", "entity @e[tag=two]", "entity @e[tag=nobody]", "entity @a", "entity Nobody_Has_This",
                  f"blocks {p.w(6, 0, 3)} {p.w(6, 1, 5)} {p.w(6, 0, 8)} all", f"blocks {p.w(8, 1, 5)} {p.w(6, 0, 3)} {p.w(6, 0, 8)} all",
                  f"blocks {p.w(8, 1, 5)} {p.w(6, 0, 3)} {p.w(6, 0, 8)} masked", f"blocks {p.w(6, 5, 3)} {p.w(8, 6, 5)} {p.w(6, 0, 8)} masked",
                  f"blocks {p.w(6, 5, 3)} {p.w(8, 6, 5)} {p.w(6, 5, 8)} all", f"blocks {chest} {chest} {other} all", f"blocks {chest} {chest} {chest} all",
                  f"blocks {p.w(0, 0, 0)} {p.w(31, 32, 31)} {p.w(0, 0, 0)} all", f"blocks {chest} {chest} {far} all",
                  "stopwatch probe:watch 0..", "stopwatch probe:watch ..0", "stopwatch probe:watch 1000..", "stopwatch probe:none 0..",
                  f"items block {chest} container.* diamond", f"items block {chest} container.* *", f"items block {chest} container.2 stone", f"items block {chest} container.* apple",
                  f"items block {other} container.* *", f"slots block {chest} container.*", f"slots block {chest} container.2", f"slots block {chest} hotbar.*",
                  "slots entity @s hotbar.*", "slots entity @e[tag=two] hotbar.*", "items entity @s hotbar.* *", "items entity @e[tag=nobody] hotbar.* *"))
    # The same block entity in another place: it holds the same, and then it does not.
    p.console(f"clone {chest} {chest} {other}")
    both(p, out, (f"blocks {chest} {chest} {other} all",))
    p.console(f"data merge block {other} {{Items:[]}}")
    p.said(p.a, f"item replace block {other} container.2 with diamond 4")
    both(p, out, (f"blocks {chest} {chest} {other} masked",))
    # Behind one another, with several who ask.
    asked(p, out, ("execute as @e[tag=two] if entity @s[tag=two] unless entity @s[tag=one] run say each", "execute as @e[type=marker] if score @s a matches 0.. run say no",
                   "execute as @e[type=marker] run scoreboard players set @s a 3", "execute as @e[type=marker] if score @s a matches 0..", "execute if entity @e[tag=one] if entity @e[tag=two]",
                   "execute if entity @e[tag=nobody] if entity @e[tag=two]"))
    p.console("stopwatch remove probe:watch")
    fresh(p)
    return out


def data(p) -> list:
    out = p.steps("engine_if_data")
    chest = p.w(4, 0, 4)
    p.console(f"setblock {chest} chest{{Items:[{{Slot:2b,id:\"minecraft:diamond\",count:3}},{{Slot:3b,id:\"minecraft:stone\",count:5}}]}}")
    for n in range(2):
        p.console(f"summon marker {p.w(2 + n, 0, 2)} {{Tags:[two,\"n{n}\"],data:{{list:[1,2,3]}}}}")
    p.console("data merge storage probe:s {a:{b:[{n:1},{n:2},{n:1}]},c:1b}")
    p.run(1)
    both(p, out, (f"data block {chest} Items", f"data block {chest} Items[]", f"data block {chest} Items[{{count:3}}]", f"data block {chest} Items[7]", f"data block {p.w(4, 5, 4)} Items",
                  "data block 3000000 0 3000000 Items", "data entity @e[tag=n0,limit=1] data.list[]", "data entity @e[tag=n0,limit=1] data.none", "data entity @e[tag=two] Tags",
                  "data entity @e[tag=nobody,limit=1] Tags", "data entity @s Inventory", "data storage probe:s a.b[]", "data storage probe:s a.b[{n:1}]", "data storage probe:s a.none",
                  "data storage probe:none a", "data storage probe:s {c:1b}"))
    fresh(p)
    return out


# ---------------------------------------------------------------------------- what it writes

def store(p) -> list:
    out = p.steps("engine_store")
    p.console("scoreboard objectives add a dummy")
    p.console("scoreboard objectives add h health")
    p.console("scoreboard players set #seven a 7")
    p.console("bossbar add probe:bar \"bar\"")
    for n in range(3):
        p.console(f"summon marker {p.w(2 + n, 0, 2)} {{Tags:[three]}}")
    p.run(1)
    seen = ("scoreboard players get #r a", "scoreboard players get #s a")
    for what in ("run scoreboard players get #seven a", "run scoreboard players get #none a", "run say hi", "if entity @e[tag=three]", "if entity @e[tag=nobody]", "unless entity @e[tag=nobody]",
                 "if score #seven a matches 7", "as @e[tag=three] run scoreboard players add #n a 1", "as @e[tag=nobody] run say no", "run experience query @s levels", "run nonsense",
                 "run execute if entity @e[tag=three]", "store result score #t a run scoreboard players get #seven a", "run time query gametime", "run list", "run data get entity @s Pos",
                 "run return 12", "run return fail", "run return run scoreboard players get #seven a"):
        for line in ("scoreboard players set #r a -1", "scoreboard players set #s a -1"):
            p.console(line)
        said = p.said(p.a, f"execute store result score #r a store success score #s a {what}")
        if "gametime" in what:
            said = [m.get("translate") for m in said]
        out.append((what, {"said": said, "stored": [p.said(p.a, line) for line in seen] if "gametime" not in what else p.said(p.a, seen[1])}))
    asked(p, out, ("execute store result score @e[tag=three] a run scoreboard players get #seven a", "scoreboard players get @e[tag=three,limit=1] a",
                   "execute store result score * a run scoreboard players get #seven a", "execute store result score @e[tag=nobody] a run say no",
                   "execute store result score #r none run say no", "execute store result score #r a run say yes", "execute as @e[tag=three] store success score @s a run say yes",
                   "scoreboard players get @e[tag=three,limit=1] a", "execute store result score @s h run say what comes of it", "say and then",
                   "execute store result bossbar probe:bar value run scoreboard players get #seven a", "bossbar get probe:bar value",
                   "execute store result bossbar probe:bar max run scoreboard players get #seven a", "bossbar get probe:bar max",
                   "execute store success bossbar probe:bar value run scoreboard players get #none a", "bossbar get probe:bar value",
                   "execute store result bossbar probe:none value run say no", "bossbar set probe:bar players @a",
                   "execute store result bossbar probe:bar value run scoreboard players get #seven a", "bossbar remove probe:bar"))
    # What is wrong with a command is said behind its callback (ContextChain.runExecutable): who looks at a bar sees that first, and a
    # score that is only read throws before anybody hears why the command failed.
    p.console("bossbar add probe:bar \"bar\"")
    p.console("bossbar set probe:bar players @a")
    p.console("bossbar set probe:bar value 50")
    for what in ("run scoreboard players get #none a", "run scoreboard players get #seven a", "if entity @e[tag=nobody]", "run kill @e[tag=nobody]"):
        out.append((f"a bar that is shown: {what}", in_order(p, f"execute store success bossbar probe:bar value {what}")))
        p.console("bossbar set probe:bar value 50")
    p.console("bossbar remove probe:bar")
    for what in ("run scoreboard players get #none a", "if entity @e[tag=nobody]", "run kill @e[tag=nobody]", "run scoreboard players get #seven a"):
        out.append((f"a score that is only read: {what}", {"said": p.said(p.a, f"execute store result score @s h {what}")}))
    fresh(p)
    return out


def store_data(p) -> list:
    out = p.steps("engine_store_data")
    chest = p.w(4, 0, 4)
    p.console("scoreboard objectives add a dummy")
    p.console(f"setblock {chest} chest{{Items:[{{Slot:2b,id:\"minecraft:diamond\",count:3}}]}}")
    p.console(f"summon marker {p.w(2, 0, 2)} {{Tags:[it]}}")
    p.console(f"summon marker {p.w(3, 0, 2)} {{Tags:[two]}}")
    p.console(f"summon marker {p.w(3, 0, 2)} {{Tags:[two]}}")
    p.run(1)
    for value in (7, 300, -70000, 2147483647):
        p.console(f"scoreboard players set #v a {value}")
        for kind in ("int", "float", "short", "long", "double", "byte"):
            for scale in ("1", "0.5", "-3.7", "1e30", "0"):
                p.said(p.a, f"execute store result storage probe:t {kind} {kind} {scale} run scoreboard players get #v a")
                out.append((f"{value} as {kind} by {scale}", {"it": p.said(p.a, f"data get storage probe:t {kind}")}))
    asked(p, out, ("execute store result storage probe:t a.b[0].c int 1 run scoreboard players get #v a", "data get storage probe:t a", "execute store success storage probe:t ok byte 1 run say hi",
                   "data get storage probe:t ok", "execute store success storage probe:t ok byte 1 run scoreboard players get #none a", "data get storage probe:t ok",
                   f"execute store result block {chest} Items[0].count int 1 run scoreboard players set #v a 9", f"data get block {chest} Items[0].count",
                   f"execute store result block {p.w(4, 4, 4)} Items int 1 run say no", "execute store result entity @e[tag=it,limit=1] data.n int 2 run scoreboard players get #v a",
                   "data get entity @e[tag=it,limit=1] data", "execute store result entity @e[tag=two] data.n int 2 run say no", "execute store result entity @e[tag=nobody,limit=1] data.n int 2 run say no",
                   "execute store result entity @s data.n int 2 run say yes", "execute as @e[tag=two] store result entity @s data.n int 1 run scoreboard players add #v a 1",
                   "execute as @e[tag=two] run data get entity @s data"))
    fresh(p)
    return out


# ---------------------------------------------------------------------------- what is said of it

def forks(p) -> list:
    """An error in a line that has forked is told to nobody, and the others go on; and the limits, of which one says something and one does not."""
    out = p.steps("engine_forks")
    p.console("scoreboard objectives add a dummy")
    for n in range(3):
        p.console(f"summon marker {p.w(2 + n, 0, 2)} {{Tags:[three,\"n{n}\"]}}")
    p.run(1)
    asked(p, out, ("execute run give @s diamond_sword 101", "execute as @s run give @s diamond_sword 101", "execute positioned ~ ~ ~ run give @s diamond_sword 101",
                   "execute as @e[tag=three] run give @s stone", "execute as @e[tag=three] run say hi", "execute as @a run say hi", "execute if entity @s run kill @e[tag=nobody]",
                   "execute as @e[tag=three] run scoreboard players set @s a 1", "execute at @s in probe:nowhere run say no", "execute in probe:nowhere run say no",
                   "execute as @s store result score #r none run say no", "execute as @s summon player run say no",
                   "execute as @e[tag=three] run execute if entity @s", "execute as @e[tag=three] unless entity @s", "execute as @a run execute run nonsense"))
    for limit in ("4", "3", "1", "0"):
        p.console(f"gamerule minecraft:max_command_forks {limit}")
        asked(p, out, (f"execute as @e[tag=three] run say {limit}", f"execute as @e[tag=three] at @s run say {limit}", f"execute positioned ~ ~ ~ run say {limit}",
                       f"execute run say {limit}", f"execute if entity @s run say {limit}", f"execute if entity @e[tag=nobody] run say {limit}", f"execute if entity @e[tag=three]",
                       f"execute positioned ~ ~ ~ if entity @s"))
    p.console("gamerule minecraft:max_command_forks 65536")
    for limit in ("1", "2", "3", "4", "0"):
        p.console(f"gamerule minecraft:max_command_sequence_length {limit}")
        asked(p, out, (f"say {limit}", f"execute as @e[tag=three] run say {limit}", f"execute as @e[tag=three] at @s run say {limit}"))
    p.console("gamerule minecraft:max_command_sequence_length 65536")
    # A command block counts each success of a line that has forked.
    block = p.w(5, 0, 5)
    for line in ("execute as @e[tag=three] run say hi", "execute as @e[tag=three] run kill @e[tag=nobody]", "execute if entity @e[tag=three]", "execute if entity @e[tag=nobody]",
                 "execute as @e[tag=three] if entity @s[tag=n1] run say it", "execute as @e[tag=three] run return 5"):
        p.console(f"setblock {block} command_block{{Command:\"{line}\"}}")
        p.console(f"setblock {p.w(5, 1, 5)} redstone_block")
        p.run(3)
        out.append((f"a command block: {line}", {"count": p.said(p.a, f"data get block {block} SuccessCount")}))
        p.console(f"fill {block} {p.w(5, 1, 5)} air")
    fresh(p)
    return out


def far(p) -> list:
    """What a line asks and does in another dimension than the one it begins in."""
    out = p.steps("engine_far")
    nether = "execute in minecraft:the_nether "
    p.console("scoreboard objectives add a dummy")
    p.console("execute in minecraft:the_nether run forceload add 0 0")
    # Vanilla makes the chunks around it on threads of its own, in a time of their own: it says itself when they are there. (From then on
    # who is in one is found: PersistentEntitySectionManager.updateChunkStatus, Visibility.)
    end = time.time() + PATIENCE
    while "conditional.pass" not in str(p.said(p.a, nether + "if loaded 2 70 2")):
        assert time.time() < end, f"the nether's chunk is not there after {PATIENCE:.0f} s"
        p.run(5)
    p.console("execute in minecraft:the_nether run fill 0 69 0 15 69 15 stone")
    p.console("execute in minecraft:the_nether run fill 0 70 0 15 75 15 air")
    p.console("execute in minecraft:the_nether run fillbiome 0 64 0 15 79 15 crimson_forest")     # (what it is by itself hangs on the world)
    for n in range(2):
        p.console(f"execute in minecraft:the_nether run summon marker {2 + n} 70 2 {{Tags:[there,all],Rotation:[{20 * n}f,5f]}}")
    p.console(f"summon marker {p.w(2, 0, 2)} {{Tags:[here,all]}}")
    p.run(5)
    asked(p, out, (nether + "positioned 5 70 5 if block ~ ~-1 ~ stone run setblock ~ ~ ~ gold_block", nether + "if block 5 70 5 gold_block", nether + "if block 5 70 5 stone",
                   "execute if entity @e[tag=there]", "execute if entity @e[tag=all]", "execute as @e[tag=all] at @s run say here", "execute as @e[tag=there] at @s if block ~ ~-1 ~ stone run setblock ~ ~3 ~ glass",
                   nether + "if block 2 73 2 glass", nether + "if block 3 73 2 glass", nether + "if entity @e[distance=..10]", "execute at @e[tag=there] if dimension the_nether",
                   "execute at @e[tag=there] if dimension overworld", "execute as @e[tag=there] if dimension overworld", nether + "if loaded 2 70 2", nether + "if biome 2 70 2 crimson_forest", nether + "unless biome 2 70 2 #minecraft:is_nether",
                   "execute store result score #n a if entity @e[tag=all]", "scoreboard players get #n a", "execute as @e[tag=all] run scoreboard players add #n a 10", "scoreboard players get #n a",
                   "execute as @e[tag=all] store result score @s a run scoreboard players get #n a", "execute as @e[tag=there] if score @s a matches 34", "execute as @e[tag=all] run scoreboard players get @s a",
                   nether + "positioned 6 70 6 summon marker run tag @s add made", "execute if entity @e[tag=made]", "execute at @e[tag=made] run say in it", nether + "positioned over world_surface run say it",
                   nether + "positioned 5 0 5 positioned over motion_blocking run setblock ~ ~ ~ diamond_block", nether + "if block 5 71 5 diamond_block",
                   nether + "run give @s diamond_sword 101", "execute as @e[tag=there] run give @s stone", nether + "if blocks 0 69 0 1 69 1 3 69 3 all", nether + "if blocks 5 70 5 5 70 5 6 70 6 all"))
    p.console("kill @e[type=marker]")
    p.console("execute in minecraft:the_nether run forceload remove all")
    fresh(p)
    return out


def names(p) -> list:
    """Whom a text, a message, a sign, a bar and a score name while B is in the nether: EntitySelector.findEntities looks for players among all that are online."""
    out = p.steps("engine_names")
    a, b, (x, y, z) = p.a, p.b, p.at(3, 0, 3)
    nether = "execute in minecraft:the_nether run "

    def crosses(line: str) -> None:
        p.console(line)
        for _ in range(10):
            p.run(2)
        b.send("move_player_pos", struct.pack(">dddB", *b.pos, 1))
        p.run(3)

    def heard(line: str) -> None:
        """...what is said as well: not only what the server tells."""
        mark = len(a.chat)
        p.said(a, line)
        said = [dict(m[1]) for m in a.chat[mark:] if m[0] != "system"]
        for m in said:
            m.pop("timestamp", None)
        out.append((line, {"heard": plain(said, p.names)}))
    from records_probe import plain
    p.console(f"tp {a.name} {x} {y} {z} 0 0")
    p.console(nether + "forceload add 0 0")
    end = time.time() + PATIENCE            # (as in far)
    while "conditional.pass" not in str(p.said(a, "execute in minecraft:the_nether if loaded 2 70 2")):
        assert time.time() < end, f"the nether's chunk is not there after {PATIENCE:.0f} s"
        p.run(5)
    p.console(nether + "fill 0 69 0 15 69 15 stone")
    p.console(nether + "fill 0 70 0 15 75 15 air")
    crosses(nether + f"tp {b.name} 5.5 70 5.5")
    for line in ("scoreboard objectives add a dummy", "team add t", 'bossbar add x "X"', f"scoreboard players set {b.name} a 7"):
        p.console(line)
    text = lambda who, more="": f'tellraw @s {{selector:"{who}"{more}}}'  # noqa: E731
    asked(p, out, (*(text(who) for who in (b.name, "@a", f"@a[name={b.name}]", f"@a[name=!{b.name}]", "@a[limit=1]", "@a[limit=1,sort=furthest]", "@a[distance=0..]", "@a[gamemode=spectator]", "@p", "@e[type=player]", "@a[scores={a=7}]",
                                                 "Nobody")), text("@a", ',separator:" and "'), f'execute as {b.name} run tellraw {a.name} {{selector:"@s"}}', nether + f'tellraw {a.name} {{selector:"@a[distance=0..]"}}',
                   'title @s actionbar {selector:"@a"}', f'tellraw @s {{score:{{name:"@a[name={b.name}]",objective:"a"}}}}', f'tellraw @s {{nbt:"foodLevel",entity:"{b.name}"}}', 'tellraw @a {selector:"@a"}',
                   "bossbar set x players @a", "bossbar get x players", "team join t @a", "scoreboard players add @a a 1", "team leave @a", "list", f"execute if entity {b.name}", "execute if entity @a"))
    for line in ("say <@a>", f"say <@a[name={b.name}]>", "say <@a[distance=0..]>", "say <@p>", "say <@e[type=player]>", f"execute as {b.name} run say <@s>", "me <@a>", f"msg {a.name} <@a>"):
        heard(line)
    for n, op in enumerate((0, 1)):
        at = p.w(1 + n, 0, 1)
        p.console(f'setblock {at} oak_sign{{allow_op_features:{op}b,front_text:{{messages:[{{selector:"@a"}},{{selector:"{b.name}"}},{{selector:"@a[distance=0..]"}},""]}}}}')
        asked(p, out, (f"data get block {at} front_text.messages",))
    p.console("bossbar remove x"), p.console("team remove t"), p.console("scoreboard objectives remove a")
    crosses(f"execute in minecraft:overworld run tp {b.name} {x} {y} {z}")
    p.console(nether + "forceload remove all")
    fresh(p)
    return out


def wrong(p) -> list:
    """What cannot be read, and where: the parts of it are read one behind the other."""
    out = p.steps("engine_wrong")
    asked(p, out, ("execute", "execute run", "execute as", "execute as @s", "execute as @s run", "execute nothing", "execute as @s nothing", "execute as @p[", "execute align", "execute align xx run say a",
                   "execute align w run say a", "execute align  run say a", "execute anchored nose run say a", "execute positioned 1 2 run say a", "execute positioned over nothing run say a",
                   "execute positioned over world_surface_wg run say a", "execute facing entity @s run say a", "execute if", "execute if block ~ ~ ~", "execute if block ~ ~ ~ nothing", "execute if score #a a",
                   "execute if score #a a == #b b", "execute if score #a a matches", "execute if score #a a matches 2..1", "execute if score #a a matches 1.5", "execute if stopwatch a:b 2..1", "execute if stopwatch a:b x",
                   "execute if function a:b", "execute if function a:b run say a", "execute if biome ~ ~ ~ nothing", "execute if biome ~ ~ ~ #nothing", "execute store result score #a", "execute store result score #a a",
                   "execute store result storage a:b c", "execute store result storage a:b c int", "execute store result storage a:b c int 1", "execute store result storage a:b c text 1 run say a", "execute store",
                   "execute on nobody run say a", "execute in run say a", "execute summon nothing run say a", "execute summon player", "execute run execute run execute run", "execute as @s run nonsense",
                   "execute as @s run say", "function", "function a b", "function a:b with", "function a:b with storage", "function a:b {", "function a:b [1]", "function #a:none", "function a:none", "return",
                   "return x", "return 1 2", "return run", "return run nonsense", "return 2147483648"))
    asked(p, out, ("execute run say no", "function a:b", "return 1"), p.b)
    return out


# ---------------------------------------------------------------------------- functions

def packed(p, files: dict):
    """The packs' own steps know where either server's world is (record_steps/packs.py)."""
    from record_steps import packs
    packs.write("engine", {f"data/e/function/{name}.mcfunction": lines for name, lines in files.items() if not name.startswith("#")} |
                {f"data/e/tags/function/{name[1:]}.json": {"values": lines} for name, lines in files.items() if name.startswith("#")})
    packs.anew(p)
    return packs


def called(p, out: list, lines, scores: tuple = ()) -> None:
    for line in lines:
        said = p.said(p.a, line)
        name = line
        while any(n == name for n, _ in out):
            name += " (again)"
        out.append((name, {"said": said, **{who: p.said(p.a, f"scoreboard players get {who} a") for who in scores}}))
        for who in scores:
            p.console(f"scoreboard players reset {who} a")


def functions(p) -> list:
    out = p.steps("engine_functions")
    p.console("scoreboard objectives add a dummy")
    packs = packed(p, {"one": ["say one"], "two": ["# nothing", "scoreboard players add #n a 1", "function e:three", "scoreboard players add #n a 100"], "three": ["scoreboard players add #n a 10", "tellraw @a \"three\""],
                       "wrong": ["scoreboard players add #n a 1", "give @s diamond_sword 101", "kill @e[tag=nobody]", "scoreboard players add #n a 1"], "empty": [], "who": ["tellraw @a {selector:\"@s\"}", "say it"],
                       "kills": ["tag @s add dying", "kill @s", "say still", "scoreboard players add #n a 1"], "many": ["execute as @e[tag=three] run function e:three", "scoreboard players add #n a 1000"],
                       "op": ["op Nobody"], "#pair": ["e:one", "e:three"], "#none": [], "#all": ["#e:pair", "e:empty", "e:one"], "at": ["setblock ~ ~2 ~ glass"], "deep": ["scoreboard players add #n a 1", "function e:deep"],
                       "stage": ["execute as @e[tag=three] run scoreboard players add #n a 1", "execute positioned ~ ~5 ~ run function e:at"],
                       # Who is gone is still who runs the rest: EntitySelector does not ask whether `sender.getEntity()` is in a level yet.
                       "goes_on": ["tag @s add dying", "kill @s", "execute at @s run setblock ~ ~3 ~ glass", "execute if entity @s run say here still", "execute if entity @s[tag=dying,type=marker] run say as it was",
                                   "execute if entity @s[tag=other] run say never", "execute if entity @e[tag=dying] run say never", "execute as @s positioned as @s run setblock ~ ~4 ~ glass", "scoreboard players add @s a 5",
                                   "execute if score @s a matches 5 run say it has a score", "execute store result score #n a if entity @s", "execute rotated as @s run say turned", "tellraw @a {selector:\"@s\"}",
                                   "tellraw @a {score:{name:\"@s\",objective:\"a\"}}"],
                       "last_words": ["tag @s add dying", "kill @s", "say it was @s and @e[tag=dying]", "me was @s"],
                       "both_die": ["scoreboard players add #n a 1", "execute at @s run setblock ~ ~3 ~ glass", "kill @e[tag=pair]", "say done"]})
    for n in range(3):
        p.console(f"summon marker {p.w(2 + n, 0, 2)} {{Tags:[three]}}")
    p.run(1)
    called(p, out, ("function e:one", "function e:two", "function e:wrong", "function e:empty", "function e:who", "execute as @e[tag=three,limit=1] run function e:who", "function e:many", "function e:op", "function #e:pair",
                    "function #e:none", "function #e:all", "function e:nothing", "function #e:nothing", "execute as @e[tag=three] run function e:three", "execute as @e[tag=three,limit=1] run function e:kills",
                    "execute positioned %s run function e:at" % p.w(6, 0, 6), "execute positioned %s run function e:stage" % p.w(6, 0, 6), "execute if block %s glass" % p.w(6, 2, 6),
                    "execute if block %s glass" % p.w(6, 7, 6), "execute if function e:one run say no", "execute unless function e:one run say yes"), ("#n",))
    for n, tag in enumerate(("alone", "pair", "pair", "speaks")):
        p.console(f"summon marker {p.w(8 + n, 0, 2)} {{Tags:[{tag}],Rotation:[{30 * n}f,0f]}}")
    p.run(1)
    called(p, out, ("execute as @e[tag=alone] run function e:goes_on", f"execute if block {p.w(8, 3, 2)} glass", f"execute if block {p.w(8, 4, 2)} glass", "execute as @e[tag=pair] run function e:both_die",
                    f"execute if block {p.w(9, 3, 2)} glass", f"execute if block {p.w(10, 3, 2)} glass"), ("#n",))
    out.append(("execute as @e[tag=speaks] run function e:last_words", spoken(p, "execute as @e[tag=speaks] run function e:last_words")))
    called(p, out, ("function e:one",), ())
    out.append(("one who is no operator", {"said": p.said(p.b, "function e:one")}))
    out.append(("suggested", {"it": [packs.suggested(p, line) for line in ("/function ", "/function e:t", "/function #", "/function #e:p", "/execute if function e:o")]}))
    fresh(p)
    return out


def returns(p) -> list:
    out = p.steps("engine_returns")
    p.console("scoreboard objectives add a dummy")
    p.console("scoreboard players set #seven a 7")
    packed(p, {"five": ["scoreboard players add #n a 1", "return 5", "scoreboard players add #n a 1"], "fails": ["return fail", "scoreboard players add #n a 1"], "nought": ["return 0"], "none": ["scoreboard players add #n a 1"],
               "runs": ["return run scoreboard players get #seven a", "scoreboard players add #n a 1"], "runs_wrong": ["return run scoreboard players get #none a", "scoreboard players add #n a 1"],
               "runs_many": ["execute as @e[tag=three] run return run scoreboard players add #n a 1", "scoreboard players add #n a 100"], "forks": ["return run execute as @e[tag=three] run scoreboard players add #n a 1", "say no"],
               "nobody": ["return run execute as @e[tag=nobody] run say no", "scoreboard players add #n a 1"], "not": ["execute as @e[tag=nobody] run return 3", "scoreboard players add #n a 1", "return 4"],
               "calls": ["return run function e:five", "scoreboard players add #n a 1"], "calls_none": ["return run function e:none", "scoreboard players add #n a 1"], "deep": ["function e:five", "scoreboard players add #n a 10", "return 6"],
               "if": ["execute if function e:five run return 1", "return 2"], "if_not": ["execute unless function e:nought run return 1", "return 2"], "tests": ["return run execute if entity @e[tag=three]"],
               "#pair": ["e:five", "e:runs"], "#mixed": ["e:none", "e:fails", "e:five", "e:five"], "#noughts": ["e:none", "e:none"], "each": ["return run function #e:mixed"], "each_none": ["return run function #e:noughts"],
               "picks": ["execute as @e[tag=three] if function e:is_first run scoreboard players add #n a 1"], "is_first": ["return run execute if entity @s[tag=n0]"]})
    for n in range(3):
        p.console(f"summon marker {p.w(2 + n, 0, 2)} {{Tags:[three,\"n{n}\"]}}")
    p.run(1)
    names = ("five", "fails", "nought", "none", "runs", "runs_wrong", "runs_many", "forks", "nobody", "not", "calls", "calls_none", "deep", "if", "if_not", "tests", "each", "each_none", "picks")
    called(p, out, [f"function e:{name}" for name in names] + ["function #e:pair", "function #e:mixed", "function #e:noughts"], ("#n",))
    called(p, out, [f"execute store result score #r a store success score #s a run function e:{name}" for name in names] +
           [f"execute store result score #r a store success score #s a run function #e:{name}" for name in ("pair", "mixed", "noughts")] +
           [f"execute store result score #r a store success score #s a run return run function e:{name}" for name in ("five", "fails", "none")] +
           [f"execute as @e[tag=three] store result score #r a run function e:{name}" for name in ("five", "none")], ("#r", "#s", "#n"))
    called(p, out, [f"execute {word} function e:{name} run say so" for name in ("five", "fails", "nought", "none", "runs") for word in ("if", "unless")] +
           ["execute if function #e:mixed run say so", "execute if function #e:noughts run say so", "execute unless function #e:noughts run say so", "execute if function #e:nothing run say so",
            "execute as @e[tag=three] if function e:is_first run say it", "execute as @e[tag=three] unless function e:is_first at @s run say it", "return 3", "return fail", "return run say hi", "return run return 4",
            "execute as @e[tag=three] run return 3"], ("#n",))
    fresh(p)
    return out


def macros(p) -> list:
    out = p.steps("engine_macros")
    p.console("scoreboard objectives add a dummy")
    packed(p, {"m": ["say plain", "$say <$(a)> and <$(b)>"], "one": ["$tellraw @a \"$(v)\""], "sets": ["$scoreboard players set #n a $(v)", "$return $(v)"], "calls": ["$function e:$(what) {v:$(v)}"],
               "odd": ["$say $(a) $ $$(a) $(a)$(a) $"], "plain": ["say no macro at all"]})
    p.console("data merge storage probe:m {v:12,deep:{a:\"x\",b:3.5d},list:[1,2],n:5b}")
    p.console(f"setblock {p.w(4, 0, 4)} chest{{Items:[{{Slot:2b,id:\"minecraft:diamond\",count:3}}]}}")
    p.run(1)
    called(p, out, ("function e:m", "function e:m {a:1}", "function e:m {a:1,b:2}", "function e:m {a:\"a b\",b:'\"q\"'}", "function e:m {a:[1,2b],b:{c:1.5f}}", "function e:m {a:true,b:3L}", "function e:plain {a:1}",
                    "function e:odd {a:x}", "function e:sets {v:7}", "function e:sets {v:x}", "function e:sets {v:\"3 4\"}", "function e:calls {what:one,v:5}", "function e:calls {what:nothing,v:5}", "function e:calls {what:sets,v:5}",
                    "function e:sets with storage probe:m", "function e:m with storage probe:m deep", "function e:m with storage probe:m", "function e:m with storage probe:m none", "function e:m with storage probe:m list",
                    "function e:m with storage probe:m n", "function e:m with storage probe:m list[]", "function e:m with storage probe:none", "function e:plain with storage probe:m n",
                    "function e:one with block %s Items[0]" % p.w(4, 0, 4), "function e:one with block %s" % p.w(4, 5, 4), "function e:one with entity @s", "function e:one with entity @e[tag=nobody,limit=1]",
                    "execute if function e:m run say no", "execute as @s run function e:m"), ("#n",))
    for number in ("1b", "300s", "-7", "5000000000L", "1.0f", "0.1f", "0.1d", "1.5d", "-0.0d", "1e10d", "1e-5d", "123456789.987654321d", "0.0000000000000001d", "3.4028235e38f", "1e300d", "0.30000000000000004d", "100.0d", "\"0.10\""):
        out.append((f"a number: {number}", {"said": p.said(p.a, f"function e:one {{v:{number}}}")}))
    fresh(p)
    return out


def limits(p) -> list:
    """max_command_sequence_length: a run ends there, and nobody is told."""
    out = p.steps("engine_limits")
    p.console("scoreboard objectives add a dummy")
    packed(p, {"ever": ["scoreboard players add #n a 1", "function e:ever"], "ten": ["scoreboard players add #n a 1"] * 10, "stages": ["execute as @s at @s positioned ~ ~ ~ run scoreboard players add #n a 1"] * 3,
               "grows": ["execute as @e[tag=three] run function e:grows"], "calls": ["function e:ten", "function e:ten", "scoreboard players add #n a 100"]})
    for n in range(3):
        p.console(f"summon marker {p.w(2 + n, 0, 2)} {{Tags:[three]}}")
    p.run(1)
    for limit in (1, 2, 5, 11, 12, 13, 25, 1000):
        p.console(f"gamerule minecraft:max_command_sequence_length {limit}")
        called(p, out, [f"function e:{name}" for name in ("ever", "ten", "stages", "calls")], ("#n",))
    p.console("gamerule minecraft:max_command_sequence_length 65536")
    fresh(p)
    return out


def record(p) -> dict:
    parts = {"engine_moves": moves, "engine_on": on, "engine_if": conditions, "engine_if_data": data, "engine_store": store, "engine_store_data": store_data, "engine_forks": forks, "engine_far": far,
             "engine_names": names, "engine_wrong": wrong, "engine_functions": functions, "engine_returns": returns, "engine_macros": macros, "engine_limits": limits}
    out = {}
    for name, part in parts.items():
        if not p.only or name in p.only:
            p.clean()
            out[name] = part(p)
    return out
