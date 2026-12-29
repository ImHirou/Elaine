# SPDX-License-Identifier: GPL-3.0-or-later
# `/debug` and `/perf` (docs/conventions/commands.md, "/debug and /perf"): what is answered, and the files, which lie where the server
# runs - each of these has a folder of its own for that (own_folder).
import zipfile

TRACE_NAME = re.compile(r"debug-trace-\d{4}-\d\d-\d\d_\d\d\.\d\d\.\d\d( \(\d+\))?\.txt")
TRACE_NUMBER = re.compile(r"-?\d+\.\d\d")


def _trace_start(srv: Server, functions: dict) -> Client:
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    hears(8, a)
    make_op(srv, a, "Alice")
    _packs_write(srv.world, "trace", {f"e/{'tags/function' if name[0] == '#' else 'function'}/{name.lstrip('#')}.{'json' if name[0] == '#' else 'mcfunction'}": lines
                                      for name, lines in functions.items()})
    _packs_ask(a, "reload", "datapack list available", answers=2)
    said_one(a, "scoreboard objectives add a dummy")
    return a


def _trace_of(srv: Server, a: Client, line: str) -> tuple:
    """What the line is answered, and what the file has that it names."""
    said = run_command(a, line)["said"]
    name, = [m["with"][2] for m in said if m.get("translate", "").startswith("commands.debug.function.success.")]
    assert TRACE_NAME.fullmatch(name), said
    path = os.path.join(srv.folder, "debug", name)
    with open(path) as f:
        text = f.read()
    os.unlink(path)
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
        "forks": ["execute as @e[tag=two] run function e:nothing", "say on"], "still": ["execute in minecraft:the_nether run setblock 8 70 8 stone"],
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
            [E] Unknown function 'e:nothing'                [M] Unknown function 'e:nothing'
""", text
    said, text = _trace_of(srv, a, "debug function e:still")
    assert text == """e:still
    [F] e:still size=1
        [C] execute in minecraft:the_nether run setblock 8 70 8 stone
            [E] Could not set the block                [M] Could not set the block
""", text
    # ---- of a line that has forked each error is told, a step deeper than the last, and to nobody but the file
    said, text = _trace_of(srv, a, "debug function e:forks")
    assert text == """e:forks
    [F] e:forks size=2
        [C] execute as @e[tag=two] run function e:nothing
            [E] Unknown function 'e:nothing'                [E] Unknown function 'e:nothing'        [C] say on -> 1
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


@test(own_folder=True, function_permission_level=4)
def trace_a_silent_source_says_nothing_and_its_errors_are_there(srv: Server):
    """A `debug function` that stands in a function is run by a source that says nothing (withSuppressedOutput): the file has the commands, what they
    came to and what was wrong with them, no message, and nobody is told where it lies. What stands behind it in that function is followed too."""
    a = _trace_start(srv, {"quiet": ["debug function e:loud", "scoreboard players get #none a", "scoreboard players add #n a 2"],
                           "loud": ["scoreboard players set #n a 5", "kill @e[tag=nobody]", "function e:nothing"]})
    said = run_command(a, "function e:quiet")["said"]
    assert [m["translate"] for m in said] == ["commands.function.scheduled.single"], said
    name, = os.listdir(os.path.join(srv.folder, "debug"))
    with open(os.path.join(srv.folder, "debug", name)) as f:
        text = f.read()
    assert text == """e:loud
        [F] e:loud size=3
            [C] scoreboard players set #n a 5 -> 5
            [C] kill @e[tag=nobody]
                [E] No entity was found            [C] function e:nothing
                [E] Unknown function 'e:nothing'        [C] scoreboard players get #none a
            [E] Can't get value of a for #none; none is set        [C] scoreboard players add #n a 2 -> 7
""", text


@test(own_folder=True)
def trace_two_at_once_are_two_files(srv: Server):
    """A file is one run's: of two traces in one second the second has a number behind its name - one after the other, and of two dimensions whose
    runs lie beside each other in time. Each is whole."""
    a = _trace_start(srv, {"long": [f"scoreboard players set #n a {n}" for n in range(1, 301)]})   # (of nought vanilla says "for 0 entities")
    b = srv.client()
    join(b, "Bob")
    b.send("player_loaded")
    make_op(srv, b, "Bob")
    hears(4, a, b)
    b.order = []
    b.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp @s 8.5 70 8.5"))
    crossed(b)
    b.send("player_loaded")
    hears(4, a, b)
    marks = [(c, len(c.chat)) for c in (a, b)]
    for c, _ in marks:
        c.send_together(*(("chat_command", mc.mc_str("debug function e:long")) for _ in range(3)))
    names = lambda c, mark: [m["with"][2] for m in c.said(mark) if m.get("translate") == "commands.debug.function.success.single"]      # noqa: E731
    hears_until(lambda: all(len(names(c, mark)) == 3 for c, mark in marks), a, b, what="all six are answered")
    all_names = [name for c, mark in marks for name in names(c, mark)]
    assert len(set(all_names)) == 6 and all(TRACE_NAME.fullmatch(name) for name in all_names), all_names
    assert sorted(os.listdir(os.path.join(srv.folder, "debug"))) == sorted(all_names)
    expected = "e:long\n    [F] e:long size=300\n" + "".join(
        f"        [C] scoreboard players set #n a {n}\n            [M] Set [a] for #n to {n}\n        [R = {n}] scoreboard players set #n a {n}\n"
        for n in range(1, 301))
    for name in all_names:
        with open(os.path.join(srv.folder, "debug", name)) as f:
            text = f.read()
        assert text == expected, (name, [(n, *pair) for n, pair in enumerate(zip(text.splitlines(), expected.splitlines())) if pair[0] != pair[1]][:3])


@test(heavy=True, own_folder=True, function_permission_level=4, level_type="minecraft:normal", level_seed=20261123)
def trace_what_answers_later_is_there(srv: Server):
    """Vanilla has done a command when it returns. Of a line that is followed a search is done at once here as well, and stands in the file with what it
    said and came to - a structure's, and that of a map -, and so do the packs; of one that has to wait for chunks, or for the disk, the file says that, and who asked
    for the trace is told what came of it."""
    srv.console("tick freeze")
    srv.wait_log("The game is frozen")
    a = _trace_start(srv, {"places": ["locate structure buried_treasure", "locate structure fortress", "execute as @s run locate structure fortress"], "packs": ["datapack list enabled"],
                           "map": ["loot give @s loot {pools:[{rolls:1,entries:[{type:item,name:map,modifier:{type:exploration_map,destination:\"#minecraft:on_treasure_maps\"}}]}]}"],
                           "far": ["spreadplayers 6000 -6000 0 100 false @e[tag=far]", "say on"], "saves": ["save-all"]})
    said, text = _trace_of(srv, a, "debug function e:places")
    lines = text.splitlines()
    found = re.fullmatch(r"            \[M\] The nearest minecraft:buried_treasure is at \[-295, ~, 57\] \((\d+) blocks away\)", lines[3])
    assert found and lines[2] == "        [C] locate structure buried_treasure", text
    assert lines[4] == f"        [R = {found[1]}] locate structure buried_treasure", text
    wrong = 'Could not find a structure of type "minecraft:fortress" nearby'
    assert lines[5:] == ["        [C] locate structure fortress", f"            [E] {wrong}                [M] {wrong}",
                         "        [C] execute as @s run locate structure fortress -> 0"], text
    said, text = _trace_of(srv, a, "debug function e:packs")
    assert "[C] datapack list enabled\n            [M] There are " in text and "[R = " in text and "[L]" not in text, text
    said, text = _trace_of(srv, a, "debug function e:map")
    assert text.count("[M] Dropped ") == 1 and "        [R = 1] loot give @s loot " in text and "[L]" not in text, text
    # ---- what waits
    said_one(a, "summon armor_stand ~ ~ ~ {Tags:[far],NoGravity:1b}")
    for function, words, answer in (("far", "spreadplayers 6000 -6000 0 100 false @e[tag=far]", "commands.spreadplayers.success.entities"),
                                    ("saves", "save-all", "commands.save.success")):
        mark = len(a.chat)
        said, text = _trace_of(srv, a, f"debug function e:{function}")
        assert f"        [C] {words}\n" in text and "            [L] not waited for: who asked for this trace is told what it comes to\n" in text, text
        hears_until(lambda: any(m.get("translate") == answer for m in a.said(mark)), a, what=answer)        # noqa: B023


@test()
def trace_who_asks_by_rcon_is_told_what_waited():
    """A line of a followed function that waits for Mojang: the file says so, and who asked for the trace - here by RCON - is answered when that is done, with
    both. Of `/perf` RCON is told at once that it has begun, and the log has the rest."""
    mock, world = _RconMojang(), tempfile.mkdtemp(prefix="world-")
    _packs_write(world, "trace", {"e/function/bans.mcfunction": ["ban CAROL for later", "say on"]})
    srv, port = _rcon_server(world=world, online_mode="true", session_server=mock.url, profile_server=mock.url, own_folder=True, function_permission_level=4)
    try:
        c = _RconClient(port).login()
        c.sock.sendall(c.packet(1, 2, b"debug function e:bans"))
        deadline = time.time() + 20
        while not mock.names:
            assert time.time() < deadline, "nobody was asked"
            time.sleep(0.01)
        c.sock.settimeout(0.1)
        try:
            raise AssertionError(f"answered before it was done: {c.answer()}")
        except TimeoutError:
            pass
        c.sock.settimeout(30)
        mock.open.set()
        rid, _, said = c.answer()
        name, = os.listdir(os.path.join(srv.folder, "debug"))
        assert (rid, said) == (1, f"Traced 2 command(s) from function 'e:bans' to output file {name}Banned Carol: for later"), said
        with open(os.path.join(srv.folder, "debug", name)) as f:
            text = f.read()
        assert text == """e:bans
    [F] e:bans size=2
        [C] ban CAROL for later
            [L] not waited for: who asked for this trace is told what it comes to
        [C] say on -> 1
""", text
        assert c.run("perf start") == "Started a 10-second performance profiling run (use '/perf stop' to stop early)"
        assert c.run("difficulty") == "The difficulty is Normal"        # (a loop has begun)
        assert c.run("perf stop") == ""
        srv.wait_log("Compressed to debug/profiling/")
    finally:
        mock.open.set()
        srv.stop()
        mock.stop()
        shutil.rmtree(world, ignore_errors=True)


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
    dimensions = join(a, "Alice")["login"]["dimensions"]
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
    assert os.listdir(folder) == [saved["with"][0]] and saved["with"][0].endswith(f"-{mc.META['version'].replace('.', '_')}.zip"), (os.listdir(folder), saved)
    with zipfile.ZipFile(os.path.join(folder, saved["with"][0])) as z:
        assert z.testzip() is None
        names = set(z.namelist())
        of = {name: z.read(name).decode() for name in names}
    assert names == {"system.txt", "server/profiling.txt", "server/profiling.json", "server/gamerules.txt",
                     *(f"server/metrics/ticking-{d.removeprefix('minecraft:').replace(':', '/')}.csv" for d in dimensions)}, names
    report = json.loads(of["server/profiling.json"])
    assert report["ticks"] == ticks and report["stood"] == [], report
    assert [d["name"] for d in report["dimensions"]] == dimensions
    overworld = report["dimensions"][0]
    assert overworld["loops"] == ticks and overworld["loops_not_measured"] == 0 and overworld["entity_types"] == {"minecraft:cow": 1, "minecraft:player": 1}, overworld
    assert overworld["players"] == {"mean": 1.0, "p95": 1, "most": 1} and overworld["bytes_sent"]["most"] > 0, overworld
    # (What the phases took is what the loop took: no part of it is left out.)
    parts = sum(p["mean_ms"] for p in overworld["phases"].values())
    assert abs(parts - overworld["loop"]["mean_ms"]) < 0.05, (parts, overworld["loop"])
    assert all(d["loops"] > 0 for d in report["dimensions"]), report
    rows = of["server/metrics/ticking-overworld.csv"].splitlines()
    assert rows[0].startswith("@tick,ticktime,") and len(rows) == ticks + 1 and all(row.count(",") == rows[0].count(",") for row in rows)
    assert "Tick span: %d ticks" % ticks in of["server/profiling.txt"] and "minecraft:keep_inventory=false" in of["server/gamerules.txt"]
    assert f"Minecraft Version ID: {META['version']}" in of["system.txt"] and "Alice" not in of["system.txt"]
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


@test(own_folder=True)
def trace_perf_waits_for_a_dimension_that_is_late(srv: Server):
    """The dimension that is slow is the one it is asked for: a loop of the nether's that has not ended when the ten seconds are over is waited for, and is in
    the report with all it took. Who asked has left by then: the log has the file, and nothing is said to anybody."""
    a = _trace_start(srv, {"long": ["scoreboard players add #n a 1"] * 200 + ["execute if score #n a matches ..400000 run function e:long"]})
    b = srv.client()
    join(b, "Bob")
    hears(3, a, b)
    said_one(a, "gamerule max_command_sequence_length 10000000")
    assert said_one(a, "execute in minecraft:the_nether run forceload add 0 0")["translate"] == "commands.forceload.added.single"
    assert said_one(a, "execute in minecraft:the_nether run setblock 4 70 4 command_block{Command:\"function e:long\"}")["translate"] == "commands.setblock.success"
    assert said_one(a, "perf start") == tr("commands.perf.started")
    mark = len(b.chat)
    a.send_together(("chat_command", mc.mc_str("execute in minecraft:the_nether run setblock 4 71 4 redstone_block")))
    hears(2, a, b)
    a.send("chat_command", mc.mc_str("perf stop"))
    hears(1, a, b)
    a.close()
    deadline = time.time() + 60
    while "Compressed to debug/profiling/" not in srv.read_log():
        assert time.time() < deadline, srv.read_log()[-2000:]
        hears(1, b)
    folder = os.path.join(srv.folder, "debug", "profiling")
    name, = os.listdir(folder)
    with zipfile.ZipFile(os.path.join(folder, name)) as z:
        report = json.loads(z.read("server/profiling.json"))
    assert report["stood"] == [] and [d["name"] for d in report["dimensions"]] == ["minecraft:overworld", "minecraft:the_nether", "minecraft:the_end"], report
    nether = report["dimensions"][1]
    # (Four hundred thousand lines: some ten milliseconds at the very least, and in the phase they were run in.)
    slowest = nether["slowest"][0]
    assert slowest["ms"] > 10 and next(iter(slowest["phases"])) == "block ticks", nether
    assert not any("perf" in m.get("translate", "") for m in b.said(mark)), b.said(mark)


@test(own_folder=True)
def trace_perf_says_when_it_cannot_write(srv: Server):
    """"commands.perf.reportFailed": where the folder is a file. And the next one can be begun."""
    a = _trace_start(srv, {})
    open(os.path.join(srv.folder, "debug"), "w").close()
    for _ in range(2):
        assert said_one(a, "perf start") == tr("commands.perf.started")
        mark = len(a.chat)
        a.send("chat_command", mc.mc_str("perf stop"))
        hears_until(lambda: len(a.said(mark)) >= 2, a, what="it could not be written")      # noqa: B023
        stopped, wrong = a.said(mark)
        assert stopped["translate"] == "commands.perf.stopped" and wrong == failure(tr("commands.perf.reportFailed")), (stopped, wrong)


@test(slow=True, own_folder=True)
def trace_perf_ends_by_itself(srv: Server):
    """After ten seconds, with the tick that they end in - and in a sprint, which makes more loops than are measured, too."""
    a = _trace_start(srv, {})
    said_one(a, "perf start")
    mark = len(a.chat)
    said_one(a, "tick sprint 200000")
    hears_until(lambda: any(m.get("translate") == "commands.perf.reportSaved" for m in a.said(mark)), a, what="the report was saved")
    stopped = next(m for m in a.said(mark) if m.get("translate") == "commands.perf.stopped")
    assert 10 <= float(stopped["with"][0]) < 12, stopped
