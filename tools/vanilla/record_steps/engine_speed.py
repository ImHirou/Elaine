# SPDX-License-Identifier: GPL-3.0-or-later
"""What a line of a data pack costs, on vanilla and on ours: a function that calls itself until so many commands have been run, and the
nanoseconds one of them took. Every row differs, for each is a time - so this is played only when it is asked for by its name:

    tools/vanilla/compare.py records_probe -k engine_speed -v

A virtual machine is fast when it is warm: each is run until it gets no faster, and the best is what is written. The time is that of the thread
which runs the lines, as the system counts it (/proc/.../schedstat): what else the machine does is not in it - but for the caches it takes and
the clock it slows, so what is compared is the two of one run. Without a /proc it is the time that went by."""
import os
import time

import mcproto as mc

PARTS = {"engine_speed"}
MANY = 100          # entities a line forks into
KINDS = {           # what: (its lines, how many lines' worth one of them is)
    "scoreboard players add": (["scoreboard players add #n a 1"] * 100, 1),
    "...of who runs it": (["scoreboard players add @s a 1"] * 100, 1),
    "...of a name nobody has": (["scoreboard players add timer a 1"] * 100, 1),
    "scoreboard players operation": (["scoreboard players operation #n a += #m a"] * 100, 1),
    "execute if score, and it is not": (["execute if score #n a matches ..-5 run say no"] * 100, 1),
    "execute if score, and add": (["execute if score #n a matches 0.. run scoreboard players add #m a 1"] * 100, 1),
    "execute store result score": (["execute store result score #r a run scoreboard players get #n a"] * 100, 1),
    "a call of a function of one line": (["function e:one_line"] * 100, 1),
    f"execute as {MANY} at @s if block, and add, for each": (["execute as @e[tag=many] at @s if block ~ ~-1 ~ stone run scoreboard players add #n a 1"] * 20, MANY),
    f"execute as {MANY} at @s, and none has the block, for each": (["execute as @e[tag=many] at @s if block ~ ~-1 ~ dirt run say no"] * 20, MANY),
    "execute at @s if entity in a box": (["execute at @s if entity @e[tag=many,distance=..2] run scoreboard players add #n a 1"] * 100, 1),
    "execute as one of them by its tag": (["execute as @e[tag=one] run scoreboard players add @s a 1"] * 100, 1),
    "tag add, tag remove": (["tag @s add x", "tag @s remove x"] * 50, 1),
    "tp @s": (["tp @s ~ ~ ~"] * 100, 1),
    "a macro of the same words": (["function e:macro {n:1}"] * 100, 1),
    "...of other words each time": ([f"function e:macro {{n:{n}}}" for n in range(100)], 1),
}


def clock_of(port: int):
    """How long the thread that runs the lines has run, in nanoseconds: of the server that listens on that port."""
    def text(path: str) -> str:
        with open(path) as f:
            return f.read()
    try:
        sockets = {f"socket:[{f[9]}]" for table in ("tcp", "tcp6") for f in map(str.split, text(f"/proc/net/{table}").splitlines()[1:])
                   if f[3] == "0A" and int(f[1].rsplit(":", 1)[1], 16) == port}
        for pid in filter(str.isdigit, os.listdir("/proc")):
            try:
                if not any(os.readlink(f"/proc/{pid}/fd/{fd}") in sockets for fd in os.listdir(f"/proc/{pid}/fd")):
                    continue
            except OSError:         # (somebody else's, or gone)
                continue
            for task in os.listdir(f"/proc/{pid}/task"):
                if text(f"/proc/{pid}/task/{task}/comm").strip() in ("Server thread", "tick-overworld"):
                    return lambda: int(text(f"/proc/{pid}/task/{task}/schedstat").split()[0])
    except OSError:
        pass
    print("!! no thread of the server's is found: what is written is the time that went by")
    return time.perf_counter_ns


def took(p, clock, function: str, lines: int) -> float:
    """Nanoseconds a line: the run is over when the server answers a ping behind it."""
    p.console("scoreboard players set #n a 0")
    p.sync()
    client = p.a
    begun = clock()
    client.send("chat_command", mc.mc_str(f"execute as @e[tag=one] at @s run function e:{function}"))
    p.sync()
    return (clock() - begun) / lines


def speed(p) -> list:
    from record_steps import packs
    out = p.steps("engine_speed")
    p.console("scoreboard objectives add a dummy")
    files = {"one_line": ["scoreboard players add #m a 1"], "macro": ["$scoreboard players add #m a $(n)"], "nothing": []}
    for i, (lines, _) in enumerate(KINDS.values()):
        files[f"k{i}"] = lines + [f"execute if score #left a matches 1.. run function e:again{i}"]
        files[f"again{i}"] = ["scoreboard players remove #left a 1", f"function e:k{i}"]
    packs.write("speed", {f"data/e/function/{name}.mcfunction": lines for name, lines in files.items()})
    packs.anew(p)
    p.console(f"fill {p.w(2, 0, 2)} {p.w(12, 0, 12)} stone")
    for n in range(MANY):
        p.console(f"summon marker {p.at(2, 0, 2)[0] + n % 10}.5 {p.at(0, 1, 0)[1]} {p.at(2, 0, 2)[2] + n // 10}.5 {{Tags:[many]}}")
    p.console(f"summon marker {p.w(6, 1, 14)} {{Tags:[one]}}")
    p.console("gamerule minecraft:max_command_sequence_length 100000000")
    p.run(1)
    clock = clock_of(p.port)
    for i, (name, (lines, worth)) in enumerate(KINDS.items()):
        rounds = max(1, 100_000 // (len(lines) * worth))
        best, times = float("inf"), []
        for _ in range(12):
            p.console(f"scoreboard players set #left a {rounds - 1}")
            times.append(took(p, clock, f"k{i}", rounds * len(lines) * worth))
            if len(times) > 4 and min(times[-3:]) > best * 0.97:
                break
            best = min(best, times[-1])
        out.append((name, {"nanoseconds": round(min(times))}))
    p.console("gamerule minecraft:max_command_sequence_length 65536")
    p.console("kill @e[type=marker]")
    p.run(2)
    return out


def record(p) -> dict:
    return {"engine_speed": speed(p)} if "engine_speed" in p.only else {}
