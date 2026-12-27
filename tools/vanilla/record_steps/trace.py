# SPDX-License-Identifier: GPL-3.0-or-later
"""`/debug` and `/perf` (docs/conventions/commands.md): the answers, and the files that `/debug function` writes, line for line. How long something took and
how often it ticked meanwhile are each server's own, and so is what is in an archive of `/perf`: of that only what is said is compared."""
import re
import time
from pathlib import Path

import mcproto as mc
from record_steps import packs
from record_steps.engine import fresh, packed

PARTS = {"trace_function", "trace_clock"}
NAME = re.compile(r"debug-trace-[-\d_.]+(?: \(\d+\))?\.txt")
NUMBER = re.compile(r"\d+\.\d\d")


def folder() -> Path:
    """Where this server runs: vanilla in its own directory, ours in that of the recording (compare.py)."""
    of = packs.packs_folder()
    return (packs.VANILLA if packs.VANILLA in of.parents else of.parent.parent) / "debug"


def masked(v):
    """What it says without what is another at every run."""
    if isinstance(v, str):
        return NUMBER.sub("<number>", NAME.sub("<file>", v))
    if isinstance(v, list):
        return [masked(x) for x in v]
    return {k: masked(x) for k, x in v.items()} if isinstance(v, dict) else v


def names(v):
    if isinstance(v, str):
        yield from NAME.findall(v)
    for x in v.values() if isinstance(v, dict) else v if isinstance(v, list) else ():
        yield from names(x)


def traced(p, line: str) -> dict:
    said = p.said(p.a, line)
    out = {"said": masked(said), "file": "none"}
    for name in names(said):
        at = folder() / name
        for _ in range(100):        # (it is closed when the run is over, which is behind the answer)
            if at.exists():
                break
            time.sleep(0.02)
        p.sync()
        if at.exists():
            out["file"] = at.read_text().replace(p.a.name, "<A>").splitlines()
            at.unlink()
    return out


def functions(p) -> list:
    out = p.steps("trace_function")
    p.console("scoreboard objectives add a dummy")
    packed(p, {
        "says": ["say one", "tellraw @s \"two\"", "gamerule keep_inventory", "scoreboard players set #n a 5", "scoreboard players add #n a 1", "scoreboard players get #none a"],
        "wrong": ["kill @e[tag=nobody]", "give @s diamond_sword 101", "setblock 29999999 0 0 stone", "function e:nothing", "scoreboard players set #n nothing 1", "say on"],
        "forks": ["execute as @e[tag=three] run scoreboard players add #n a 1", "execute as @e[tag=three] run kill @e[tag=nobody]", "execute as @e[tag=nobody] run say no", "execute as @e[tag=three] in minecraft:nowhere run say no",
                  "execute as @e[tag=three] run function e:nothing", "execute as @e[tag=three] run function e:five", "execute in minecraft:nowhere run say no", "execute if entity @e[tag=three]", "execute unless entity @e[tag=three]",
                  "execute as @e[tag=three] if entity @s"],
        "five": ["return 5"], "fails": ["return fail"], "runs": ["return run scoreboard players get #n a", "say never"], "runs_function": ["return run function e:five", "say never"], "runs_wrong": ["return run kill @e[tag=nobody]"],
        "calls": ["function e:five", "function e:fails", "function #e:both", "function e:deep", "say on"], "deep": ["function e:deeper", "say deep"], "deeper": ["say deeper", "kill @e[tag=nobody]"],
        "if": ["execute if function e:five run say yes", "execute if function e:fails run say no", "execute unless function e:fails run say yes", "execute if function e:nothing run say no"],
        "store": ["execute store result score #n a run scoreboard players get #n a", "execute store success score #n a run kill @e[tag=nobody]", "execute store result score #n a run function e:five"],
        "macro": ["say plain", "$say $(x)"], "with": ["function e:macro {x:\"filled\"}", "function e:macro {y:1}", "function e:macro"], "empty": [], "comments": ["# nothing", "", "say \\", "  together"],
        "places": ["locate structure village_plains", "locate biome plains", "locate biome #is_ocean", "execute as @s run locate biome desert"],
        "tags": ["tag @s add traced", "tag @s add traced", "tag @s remove traced"], "me": ["me waves", "msg @s hello", "teammsg hello"], "#both": ["e:five", "e:says"], "#mixed": ["e:macro", "e:five", "e:empty"], "#none": [], "none": []})
    for n in range(3):
        p.console(f"summon marker {p.w(2 + n, 0, 2)} {{Tags:[three]}}")
    p.run(1)
    for what in ("says", "wrong", "forks", "runs", "runs_function", "runs_wrong", "calls", "if", "store", "macro", "with", "empty", "comments", "places", "tags", "me", "#both", "#mixed", "#none", "nothing", "#nothing"):
        what = f"#e:{what[1:]}" if what[0] == "#" else f"e:{what}"
        out.append((what, traced(p, f"debug function {what}")))
    for line in ("return run debug function e:five", "execute as @e[tag=three] run debug function e:five", "execute as @e[tag=three,limit=1] run debug function e:says", "execute as @e[tag=nobody] run debug function e:five",
                 "scoreboard players set #n a 77", "execute store result score #n a run debug function e:five", "scoreboard players get #n a", "execute store result score #n a run debug function e:none", "execute store success score #n a run debug function e:calls", "execute if function e:five run debug function e:five", "debug function", "debug function e:five {}"):
        out.append((line, traced(p, line)))
    out.append(("one who is no operator", {"said": p.said(p.b, "debug function e:five")}))
    out.append(("suggested", {"it": [packs.suggested(p, line) for line in ("/debug ", "/debug function e:f", "/debug function #e:", "/perf ")]}))
    p.console("gamerule minecraft:send_command_feedback false")
    out.append(("with no feedback", traced(p, "debug function e:tags")))
    p.console("gamerule minecraft:send_command_feedback true")
    fresh(p)
    return out


def clock(p) -> list:
    """(The recording steps the game by itself, and the ticks a server counts are its loops: what is said is compared, and of the numbers their form.)"""
    out = p.steps("trace_clock")

    def step(name: str, line: str) -> None:
        said = masked(p.said(p.a, line))
        for m in said:
            if isinstance(m, dict) and m.get("translate") in ("commands.debug.stopped", "commands.perf.stopped"):
                m["with"][1] = type(m["with"][1]).__name__
        out.append((name, {"said": said}))

    for line in ("debug stop", "debug start", "debug start"):
        step(line + (" again" if any(line == n for n, _ in out) else ""), line)
    p.run(5)
    step("debug stop after some ticks", "debug stop")
    step("debug stop once more", "debug stop")
    step("perf stop", "perf stop")
    step("perf start", "perf start")
    p.sync()
    step("perf start again", "perf start")
    # It is stopped, and what comes of it is waited for: else it would be said ten seconds later, to whatever is recorded then.
    mark = len(p.a.chat)
    p.a.send("chat_command", mc.mc_str("perf stop"))
    for _ in range(1500):
        p.sync()
        if len(p.a.said(mark)) >= 2:
            break
        time.sleep(0.02)
    said = p.a.said(mark)
    for name in (m["with"][0] for m in said if isinstance(m, dict) and m.get("translate") == "commands.perf.reportSaved"):
        (folder() / "profiling" / name).unlink(missing_ok=True)
        out.append(("an archive of its name", {"like": re.sub(r"\d", "0", name[:19]), "ends": name[-9:]}))
    out.append(("perf stop, and what comes of it", {"said": [m.get("translate") for m in said]}))
    return out


def record(p) -> dict:
    wants = lambda part: not p.only or part in p.only       # noqa: E731
    return {part: play(p) for part, play in (("trace_function", functions), ("trace_clock", clock)) if wants(part)}
