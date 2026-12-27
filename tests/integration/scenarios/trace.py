# SPDX-License-Identifier: GPL-3.0-or-later
# `/debug` and `/perf` (docs/conventions/commands.md, "/debug and /perf"): what is answered, and the files, which lie where the server
# runs - each of these has a folder of its own for that (own_folder).
import zipfile

TRACE_NAME = re.compile(r"debug-trace-\d{4}-\d\d-\d\d_\d\d\.\d\d\.\d\d\.txt")
TRACE_NUMBER = re.compile(r"-?\d+\.\d\d")


def _trace_start(srv: Server, functions: dict) -> Client:
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    _packs_write(srv.world, "trace", {f"e/{'tags/function' if name[0] == '#' else 'function'}/{name.lstrip('#')}.{'json' if name[0] == '#' else 'mcfunction'}": lines
                                      for name, lines in functions.items()})
    _packs_ask(a, "reload", "datapack list available", answers=2)
    said_one(a, "scoreboard objectives add a dummy")
    return a


def _trace_of(srv: Server, a: Client, line: str) -> tuple:
    """What the line is answered, and what the file has that it names."""
    said = run_command(a, line)["said"]
    name = said[-1]["with"][2]
    assert TRACE_NAME.fullmatch(name), said
    path = os.path.join(srv.folder, "debug", name)
    with open(path) as f:
        text = f.read()
    os.unlink(path)         # (two in one second are one file)
    return said, text


@test(own_folder=True, function_permission_level=4)
def trace_a_function_is_written_down(srv: Server):
    """DebugCommand.Tracer, to the letter: a command, what it said, what it came to; the functions it calls, which say what they do as well; what
    is wrong, with no end of its line; of a line that has forked what each came to, and no error. Then the refusals."""
    a = _trace_start(srv, {
        "main": ["scoreboard players set #n a 5", "function e:inner", "kill @e[tag=nobody]", "execute as @e[tag=two] run kill @e[tag=nobody]",
                 "return run scoreboard players get #n a", "say never"],
        "inner": ["execute if score #n a matches 5", "return 3"],
        "far": ["execute in minecraft:the_nether run setblock 8 70 8 stone", "function e:nothing"], "again": ["debug function e:inner"],
        "macro": ["$say $(x)"], "#two": ["e:inner", "e:macro", "e:other"], "other": ["say on"], "#none": []})
    for x in (4, 6):
        said_one(a, f"summon marker {x} -60 4 {{Tags:[two]}}")
    said, text = _trace_of(srv, a, "debug function e:main")
    assert len(said) == 1 and said[0]["translate"] == "commands.debug.function.success.single" and said[0]["with"][:2] == [6, "e:main"], said
    expected = """e:main
    [F] e:main size=6
        [C] scoreboard players set #n a 5
            [M] Set [a] for #n to 5
        [R = 5] scoreboard players set #n a 5
        [C] function e:inner
            [M] Running function e:inner
        [F] e:inner size=2
            [C] execute if score #n a matches 5
                [M] Test passed
            [R = 1] execute if score #n a matches 5
            [C] return 3
                [M] Function e:inner returned 3
        [C] kill @e[tag=nobody]
            [E] No entity was found                [M] No entity was found
        [C] execute as @e[tag=two] run kill @e[tag=nobody] -> 0
        [R = 0] execute as @e[tag=two] run kill @e[tag=nobody]
        [C] return run scoreboard players get #n a
            [M] #n has 5 [a]
        [R = 5] return run scoreboard players get #n a
"""
    assert text == expected, text
    # ---- done in another dimension, and said here; what is wrong with a line that calls a function
    assert said_one(a, "execute in minecraft:the_nether run forceload add 8 8")["translate"] == "commands.forceload.added.single"
    said, text = _trace_of(srv, a, "debug function e:far")
    assert text == """e:far
    [F] e:far size=2
        [C] execute in minecraft:the_nether run setblock 8 70 8 stone
            [M] Changed the block at 8, 70, 8
        [R = 1] execute in minecraft:the_nether run setblock 8 70 8 stone
        [C] function e:nothing
            [E] Unknown function e:nothing                [M] Unknown function e:nothing
""", text
    # ---- several: one that cannot be filled in is said to who asked, and the others are followed
    said, text = _trace_of(srv, a, "debug function #e:two")
    assert said[0] == failure(tr("commands.function.error.missing_arguments", "e:macro")), said
    assert said[1]["translate"] == "commands.debug.function.success.multiple" and said[1]["with"][:2] == [3, 2], said
    assert text.endswith("        [C] return 3e:other\n\n    [F] e:other size=1\n        [C] say on -> 1\n"), text
    said, text = _trace_of(srv, a, "debug function #e:none")
    assert said[0]["with"][:2] == [0, 0] and text == "", (said, text)
    # ---- none inside of one, none behind `return run`, none there is not - and those leave no file
    said, text = _trace_of(srv, a, "debug function e:again")
    assert "[C] debug function e:inner\n            [E] Can't trace from inside of function                [M] Can't trace from inside of function\n" in text, text
    assert said_one(a, "return run debug function e:inner") == failure(tr("commands.debug.function.noReturnRun"))
    assert said_one(a, "debug function e:nothing") == failure(tr("arguments.function.unknown", "e:nothing"))
    assert os.listdir(os.path.join(srv.folder, "debug")) == []
    # ---- where it cannot be written that is said, and what was followed all the same
    os.rmdir(os.path.join(srv.folder, "debug"))
    open(os.path.join(srv.folder, "debug"), "w").close()
    said = run_command(a, "debug function e:inner")["said"]
    assert said[0] == failure(tr("commands.debug.function.traceFailed")) and said[1]["with"][:2] == [0, 0], said


@test()
def trace_the_clock_counts_ticks(srv: Server):
    """`/debug start`, `stop`: DebugCommand.start, stop - from the next tick's beginning to the line that ends it, in the ticks of the overworld."""
    a, b = srv.client(), srv.client()
    join(a, "Alice"), join(b, "Bob")
    hears(3, a, b)
    make_op(srv, a, "Alice")
    hears(3, a, b)
    assert said_one(a, "debug stop") == failure(tr("commands.debug.notRunning"))
    assert said_one(a, "debug start") == tr("commands.debug.started")
    assert said_one(a, "debug start") == failure(tr("commands.debug.alreadyRunning"))
    # (Whoever is no operator has no such command: what is wrong is said, and where.)
    assert len(run_command(b, "debug stop")["said"]) == 2
    hears(20, a, b)
    said = said_one(a, "debug stop")
    assert said["translate"] == "commands.debug.stopped", said
    seconds, ticks, rate = said["with"]
    assert TRACE_NUMBER.fullmatch(seconds) and TRACE_NUMBER.fullmatch(rate) and 20 <= ticks < 400, said
    assert said_one(a, "debug stop") == failure(tr("commands.debug.notRunning"))
    # In one tick: it has not begun, and comes to nothing - and begins all the same.
    mark = len(a.chat)
    a.send_together(*(("chat_command", mc.mc_str(line)) for line in ("debug start", "debug stop")))
    hears(3, a, b)
    said = a.said(mark)
    assert said[0] == tr("commands.debug.started"), said
    if said[1]["with"][1] == 0 and said[1]["with"][2] == "NaN":     # (nearly always: unless a tick began between the two)
        assert said[1]["with"][0] == "0.00", said
        assert said_one(a, "debug start") == failure(tr("commands.debug.alreadyRunning"))


@test(own_folder=True)
def trace_perf_writes_what_every_dimension_did(srv: Server):
    """`/perf start`, `stop`: PerfCommand's answers, and an archive under debug/profiling with the phases of each dimension's loop."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    said_one(a, "summon cow 8 -60 8 {NoAI:1b}")
    assert said_one(a, "perf stop") == failure(tr("commands.perf.notRunning"))
    assert said_one(a, "perf start") == tr("commands.perf.started")
    assert said_one(a, "perf start") == failure(tr("commands.perf.alreadyRunning"))
    hears(20, a)
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str("perf stop"))
    hears_until(lambda: len(a.said(mark)) >= 2, a, what="the report was saved")
    stopped, saved = a.said(mark)
    assert stopped["translate"] == "commands.perf.stopped" and saved["translate"] == "commands.perf.reportSaved", (stopped, saved)
    seconds, ticks, rate = stopped["with"]
    assert TRACE_NUMBER.fullmatch(seconds) and TRACE_NUMBER.fullmatch(rate) and ticks >= 20, stopped
    folder = os.path.join(srv.folder, "debug", "profiling")
    assert os.listdir(folder) == [saved["with"][0]] and saved["with"][0].endswith("-26_3.zip"), (os.listdir(folder), saved)
    with zipfile.ZipFile(os.path.join(folder, saved["with"][0])) as z:
        assert z.testzip() is None
        names = set(z.namelist())
        of = {name: z.read(name).decode() for name in names}
    assert names == {"system.txt", "server/profiling.txt", "server/profiling.json", "server/gamerules.txt",
                     *(f"server/metrics/ticking-{d}.csv" for d in ("overworld", "the_nether", "the_end"))}, names
    report = json.loads(of["server/profiling.json"])
    assert report["ticks"] == ticks and report["stood"] == [], report
    assert [d["name"] for d in report["dimensions"]] == ["minecraft:overworld", "minecraft:the_nether", "minecraft:the_end"]
    overworld = report["dimensions"][0]
    assert overworld["loops"] == ticks and overworld["entity_types"] == {"minecraft:cow": 1, "minecraft:player": 1}, overworld
    assert overworld["players"] == {"mean": 1.0, "p95": 1, "most": 1} and overworld["bytes_sent"]["most"] > 0, overworld
    # (What the phases took is what the loop took: no part of it is left out.)
    parts = sum(p["mean_ms"] for p in overworld["phases"].values())
    assert abs(parts - overworld["loop"]["mean_ms"]) < 0.05, (parts, overworld["loop"])
    assert all(d["loops"] > 0 for d in report["dimensions"]), report
    rows = of["server/metrics/ticking-overworld.csv"].splitlines()
    assert rows[0].startswith("@tick,ticktime,") and len(rows) == ticks + 1 and all(row.count(",") == rows[0].count(",") for row in rows)
    assert "Tick span: %d ticks" % ticks in of["server/profiling.txt"] and "minecraft:keep_inventory=false" in of["server/gamerules.txt"]
    assert "Minecraft Version ID: 26.3" in of["system.txt"] and "Alice" not in of["system.txt"]
    if not plat.AS_WINDOWS:
        assert any(t["name"] == "tick-overworld" and t["ran_ms"] > 0 for t in report["threads"]), report["threads"]
    # ---- the next one, and a server that stops while it is recorded: that one leaves nothing, and is no trouble
    assert said_one(a, "perf start") == tr("commands.perf.started")
    assert srv.stop() == 0, srv.read_log()


@test(own_folder=True, pause_when_empty_seconds=1)
def trace_perf_of_a_server_that_nobody_is_on(srv: Server):
    """A server that is paused loops for what is asked of it: one records all the same, and stops with nothing lost."""
    srv.wait_log("pausing")
    for line, answer in (("debug start", "Started tick profiling"), ("debug stop", "Stopped tick profiling after"), ("perf start", "Started a 10-second")):
        since = len(srv.read_log())
        srv.console(line)
        srv.wait_log(answer, since=since)
    for _ in range(200):        # (it begins with the next loop, and may be stopped from then on)
        since = len(srv.read_log())
        srv.console("perf stop")
        srv.typed()
        if "hasn't started" not in srv.read_log()[since:]:
            break
    srv.wait_log("Compressed to debug/profiling/")
    srv.wait_log("Created debug report in")
    assert "Stopped performance profiling after" in srv.read_log()
    assert len(os.listdir(os.path.join(srv.folder, "debug", "profiling"))) == 1
