# SPDX-License-Identifier: GPL-3.0-or-later
# A world's data packs (docs/conventions/data-packs.md): what runs by itself of them, /reload, /datapack, /schedule. What a pack's file
# may be, and what of several packs is read, is tests/unit/packs'; what a vanilla server answers, tools/vanilla/record_steps/packs.py's.
import zipfile

PACKS_META = {"min_format": 129, "max_format": 129}
PACKS_BUILT_IN = ["minecart_improvements", "redstone_experiments", "trade_rebalance"]


def _packs_write(world: str, name: str, files: dict, says: str = "a pack") -> None:
    """Files of the pack `name`, by their paths under data/; a list is a function's lines, or a tag's values; bytes are what they are."""
    root = os.path.join(world, "datapacks", name)
    os.makedirs(os.path.join(root, "data"), exist_ok=True)
    with open(os.path.join(root, "pack.mcmeta"), "w") as f:
        json.dump({"pack": {"description": says, **PACKS_META}}, f)
    for path, what in files.items():
        at = os.path.join(root, "data", path)
        os.makedirs(os.path.dirname(at), exist_ok=True)
        with open(at, "wb") as f:
            f.write(what if isinstance(what, bytes) else _packs_text(path, what).encode())


def _packs_text(path: str, what) -> str:
    if isinstance(what, str):
        return what
    return "\n".join(what) + "\n" if path.endswith(".mcfunction") else json.dumps({"values": what})


def _packs_link(name: str, on: bool, says="a pack", source: str = "world", title=None) -> dict:
    """Pack.getChatLink."""
    title = title or name.removeprefix("file/")
    typed = name if all(ch.isalnum() or ch in "_-.+" for ch in name) else f'"{name}"'
    return {"translate": "chat.square_brackets",
            "with": [{"translate": "pack.nameAndSource", "with": [name, tr(f"pack.source.{source}")], "color": "gray"}],
            "color": "green" if on else "red", "insertion": typed,
            "hover_event": {"action": "show_text", "value": {"text": "", "extra": [title, "\n", says]}}}


PACKS_VANILLA = _packs_link("vanilla", True, tr("dataPack.vanilla.description"), "builtin", tr("dataPack.vanilla.name"))


def _packs_list(which: str, *links) -> dict:
    key = f"commands.datapack.list.{which}"
    if not links:
        return tr(f"{key}.none")
    said = links[0]
    if len(links) > 1:
        said = {"text": "", "extra": [x for link in links for x in ({"text": ", ", "color": "gray"}, link)][1:]}
    return tr(f"{key}.success", len(links), said)


def _packs_hear(*clients: Client, ticks: int = 1) -> None:
    """Some ticks, and what they brought, whatever it was: who comes, goes or changes dimension is told to all, with a tick of its own."""
    left = iter(range(ticks))
    pass_ticks(clients, lambda got: next(left) == ticks - 1)


def _packs_until(done, what: str, *clients: Client) -> None:
    """Until done(): what a client was told, or the log says. (A worker reads when the machine lets it, whatever the ticks are meanwhile; two minutes
    are a server that hangs.)"""
    ends = time.monotonic() + 120
    while not done():
        assert time.monotonic() < ends, f"it never came to that {what}"
        _packs_hear(*clients)


def _packs_ask(c: Client, *lines: str, answers: int = 1) -> list:
    """These lines, typed one behind the other in one tick, and their answers - which wait for what a worker reads."""
    mark = len(c.chat)
    for line in lines:
        c.send("chat_command", mc.mc_str(line))
    _packs_until(lambda: len(c.said(mark)) >= answers, f"{lines} were answered", c)
    settle(c, ticks=2)
    said = c.said(mark)
    c.mark_chat_read()
    assert len(said) == answers, (lines, said)
    return said


def _packs_score(c: Client, holder: str) -> int:
    said = said_one(c, f"scoreboard players get {holder} n")
    assert said["translate"] == "commands.scoreboard.players.get.success", said
    return said["with"][1]


def _packs_time(c: Client) -> int:
    said = said_one(c, "time query gametime")
    assert said["translate"] == "commands.time.query.gametime", said
    return said["with"][0]


def _packs_op(srv: Server, name: str = "Alice") -> Client:
    c = srv.client()
    join(c, name)
    c.send("player_loaded")
    settle(c)
    make_op(srv, c, name)
    return c


def _packs_long(srv: Server, name: str, lines: int, **more) -> None:
    """A pack that takes its time: a function with a mistake, which the log names as soon as the reading is under way, and behind it functions
    of so many lines."""
    files = {f"zz/function/long{i}.mcfunction": "say a\n" * 50_000 for i in range(lines // 50_000)}
    _packs_write(srv.world, name, {"aa/function/begun.mcfunction": ["nothing of this"], **files, **more})


def _packs_begun(srv: Server, since: int):
    return lambda: "Failed to load function aa:begun" in srv.read_log()[since:]


class _PacksWorld:
    """A world that is kept from one server to the next, and taken away in the end."""

    def __init__(self):
        self.path, self.srv = tempfile.mkdtemp(prefix="world-packs-"), None

    def __enter__(self):
        return self

    def start(self, **args) -> Server:
        self.srv = Server(EXE, world=self.path, **args)
        return self.srv

    def stop(self) -> str:
        srv, self.srv = self.srv, None
        code, log = srv.stop(), srv.read_log()
        assert code == 0, log
        os.unlink(srv.log.name)
        return log

    def __exit__(self, kind, *_):
        try:
            if self.srv and kind:       # (what went wrong may be the server's end: its log would be gone with the world)
                code = self.srv.stop()
                print(f"---- server exit code {code}, its log (tail) ----")
                print("\n".join(self.srv.read_log().splitlines()[-60:]))
                os.unlink(self.srv.log.name)
            elif self.srv:
                self.stop()
        finally:
            shutil.rmtree(self.path, ignore_errors=True)


PACKS_COUNTING = {
    "a/function/load.mcfunction": ["scoreboard objectives add n dummy", "scoreboard players add loads n 1", "scoreboard players set ticks n 0"],
    "a/function/tick.mcfunction": ["# one more", "scoreboard players add ticks n 1"],
    "minecraft/tags/function/load.json": ["a:load"], "minecraft/tags/function/tick.json": ["a:tick"]}


@test()
def packs_load_runs_once_and_tick_with_every_tick():
    """What `minecraft:load` holds runs in the first tick, ahead of what `minecraft:tick` holds, which runs in every tick of a game
    that runs - and nobody is told what they answer. A reload has `load` run again, once the game runs."""
    with _PacksWorld() as w:
        _packs_write(w.path, "counting", PACKS_COUNTING)
        a = _packs_op(w.start())
        run_command(a, "tick freeze")
        ticks = _packs_score(a, "ticks")
        assert ticks > 0 and _packs_score(a, "loads") == 1, ticks
        settle(a, ticks=5)
        assert _packs_score(a, "ticks") == ticks, "a game that stands ran a tick function"
        step_game(a, 7)
        assert _packs_score(a, "ticks") == ticks + 7
        assert _packs_ask(a, "reload", "datapack list available", answers=2) == [tr("commands.reload.success"), _packs_list("available")]
        assert (_packs_score(a, "loads"), _packs_score(a, "ticks")) == (1, ticks + 7), "load ran in a game that stands"
        step_game(a, 1)
        assert (_packs_score(a, "loads"), _packs_score(a, "ticks")) == (2, 1)
        step_game(a, 2)
        assert (_packs_score(a, "loads"), _packs_score(a, "ticks")) == (2, 3)


@test()
def packs_reload_reads_them_anew_and_a_line_behind_it_knows_them(srv: Server):
    """A line that is typed behind `/reload` finds what the packs hold then; a function with a mistake is not there, and the log says
    which line; a predicate with one has all of it stay as it was; and what is new is switched on."""
    a = _packs_op(srv)
    assert said_one(a, "schedule function a:f 1000s") == failure(tr("arguments.function.unknown", "a:f"))
    _packs_write(srv.world, "p", {"a/function/f.mcfunction": ["say one"], "a/function/old.mcfunction": []})
    reloaded, scheduled = _packs_ask(a, "reload", "schedule function a:f 1000s", answers=2)
    assert reloaded == tr("commands.reload.success") and scheduled["translate"] == "commands.schedule.created.function", scheduled
    assert _packs_ask(a, "datapack list enabled") == [_packs_list("enabled", PACKS_VANILLA, _packs_link("file/p", True))]

    since = len(srv.read_log())
    _packs_write(srv.world, "p", {"a/function/f.mcfunction": ["say one", "", "no command"], "a/function/slash.mcfunction": ["/say one"]})
    _, unknown, fine = _packs_ask(a, "reload", "schedule function a:f 1000s", "schedule function a:old 1000s", answers=3)
    assert unknown == failure(tr("arguments.function.unknown", "a:f")), unknown
    assert fine["translate"] == "commands.schedule.created.function", fine
    log = srv.read_log()[since:]
    assert "Failed to load function a:f: Whilst parsing command on line 3: Unknown or incomplete command" in log, log
    assert "Failed to load function a:slash: Unknown or invalid command '/say one' on line 1 (did you mean 'say'?" in log, log

    os.unlink(os.path.join(srv.world, "datapacks", "p", "data", "a", "function", "old.mcfunction"))
    _packs_write(srv.world, "p", {"a/predicate/broken.json": "{"})
    since = len(srv.read_log())
    _, failed, kept = _packs_ask(a, "reload", "schedule function a:old 999s", answers=3)
    assert failed == failure(tr("commands.reload.failure")), failed
    assert kept["translate"] == "commands.schedule.created.function", "what there was did not stay"
    assert "a:broken" in srv.read_log()[since:]


@test()
def packs_reload_tells_nobody_what_he_has(srv: Server):
    """Vanilla tells every client all its tags, recipes and advancements with every reload. Of a pack that says nothing of them they are what each
    has: nothing of it is sent - and a client has all of it still."""
    a = _packs_op(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    settle(a, b)
    run_command(a, "give @a stone")
    settle(a, b, ticks=6)
    assert b.tags and b.recipe_sets and b.advancements
    b.order, packets = [], len(b.advancement_packets)
    _packs_write(srv.world, "p", {"a/function/f.mcfunction": ["say one"]})
    _packs_ask(a, "reload", "datapack list available", answers=2)
    assert said_one(a, "schedule function a:f 1000s")["translate"] == "commands.schedule.created.function"
    settle(a, b, ticks=4)
    told = [name for name in b.order if name in ("update_tags", "update_recipes", "recipe_book_settings", "recipe_book_add", "update_advancements")]
    assert not told and len(b.advancement_packets) == packets, told


@test()
def packs_a_stop_waits_for_no_reading():
    """A server that is to stop while a worker reads a pack that takes long does so at once: the reading is given up, and what the games have to
    write is written - it does not wait behind that."""
    with _PacksWorld() as w:
        srv = w.start()
        a = _packs_op(srv)
        run_command(a, "setblock 3 -58 3 gold_block")
        since = len(srv.read_log())
        _packs_long(srv, "long", 4_000_000)
        a.send("chat_command", mc.mc_str("reload"))
        _packs_until(_packs_begun(srv, since), "the pack was being read", a)
        log = w.stop()   # (thirty seconds, then it is killed: the code is not 0)
        assert "The data packs are read no further: the server stops" in log[since:] and "functions, " not in log[since:], log[since:]
        shutil.rmtree(os.path.join(w.path, "datapacks", "long"))
        a = _packs_op(w.start())
        assert said_one(a, "setblock 3 -58 3 gold_block") == failure(tr("commands.setblock.failed")), "what was built was not written"


@test()
def packs_two_dimensions_ask_at_once(srv: Server):
    """What two games ask for in one tick is done one after the other, and each is told of its own; both have the same packs then."""
    a = _packs_op(srv)
    b = srv.client()
    join(b, "Bob")
    b.send("player_loaded")
    a.expect("player_info_update")
    settle(a, b)
    make_op(srv, b, "Bob")
    settle(a, b)
    cross_over(b, "execute in minecraft:the_nether run tp @s 8.5 70 8.5")
    settle(a, b)
    for name in ("one", "two"):
        _packs_write(srv.world, name, {f"x/function/{name}.mcfunction": ["say one"]}, says=name)
    marks = {c: len(c.chat) for c in (a, b)}
    links = [_packs_link("file/one", True, "one"), _packs_link("file/two", True, "two")]
    a.send("chat_command", mc.mc_str("reload"))
    b.send("chat_command", mc.mc_str("reload"))
    for c in (a, b):
        c.send("chat_command", mc.mc_str("datapack list enabled"))
        c.send("chat_command", mc.mc_str("schedule function x:two 1000s append"))
    own = {c: lambda c=c: [m for m in c.said(marks[c]) if isinstance(m, dict) and m.get("translate") != "chat.type.admin"] for c in (a, b)}
    _packs_until(lambda: all(len(own[c]()) >= 3 for c in (a, b)), "both were answered", a, b)
    for c in (a, b):
        said = own[c]()
        assert said[:2] == [tr("commands.reload.success"), _packs_list("enabled", PACKS_VANILLA, *links)], said
        assert said[2]["translate"] == "commands.schedule.created.function", said


@test()
def packs_a_line_that_names_what_they_hold_waits_whoever_typed_it():
    """MinecraftServer.reloadResources stands still until the packs are there, and packets are read between two ticks: whatever anybody types behind a `/reload` is done with the new ones. Here a
    line of somebody else's waits for them if it names something of theirs, wherever in it that stands, and is done at once if it does not. What comes by RCON is a task, which vanilla does while it
    stands still: with the packs there were."""
    srv, port = _rcon_server()
    try:
        a, b = _packs_op(srv), srv.client()
        join(b, "Bob")
        b.send("player_loaded")
        _packs_hear(a, b, ticks=4)
        make_op(srv, b, "Bob")
        settle(a, b)  # (she is told of it as well)
        _packs_write(srv.world, "p", {"a/function/which.mcfunction": ['tellraw @a "old"']})
        _packs_ask(a, "reload", "datapack list available", answers=2)
        rcon = _RconClient(port).login()
        _packs_hear(a, b, ticks=4)
        since, mark = len(srv.read_log()), len(b.chat)
        _packs_long(srv, "long", 300_000)
        _packs_write(srv.world, "p", {"a/function/which.mcfunction": ['tellraw @a "new"'], "a/predicate/sure.json": '{"type":"minecraft:random_chance","chance":2.0}'})
        a.send("chat_command", mc.mc_str("reload"))
        _packs_until(_packs_begun(srv, since), "the packs were being read", a, b)
        for line in ("execute as @s run function a:which", "execute if predicate a:sure run difficulty", "time query gametime"):
            b.send("chat_command", mc.mc_str(line))
        answer = rcon.run("function a:which")
        meanwhile = "Loaded " not in srv.read_log()[since:]
        # (What is said to him, and not what operators read of the others: five things, however it goes.)
        heard = lambda: [m for m in b.said(mark) if not (isinstance(m, dict) and m.get("translate") == "chat.type.admin")]
        _packs_until(lambda: len(heard()) >= 5, "Bob was answered", a, b)
        said = [m.get("translate") if isinstance(m, dict) else m for m in heard()]
        assert "Running function a:which" in answer, answer
        # (By the time RCON is answered the packs may have been read, on a machine that is quick: then it was the new one.)
        assert "commands.difficulty.query" in said and "new" in said, (meanwhile, said)
        assert not meanwhile or (said.count("old"), said.count("new")) == (1, 1), said
        assert said.index("commands.function.scheduled.single") < said.index("commands.difficulty.query"), said
        if meanwhile:
            # (The line that names nothing of theirs stands behind his other two, for two seconds: whether they are read by then is the machine's to say.)
            assert said.count("commands.time.query.gametime") == 1, said
            assert said.index("old") < said.index("commands.function.scheduled.single") < said.index("new"), said
    finally:
        srv.stop()


@test()
def packs_a_line_goes_along_through_a_portal(srv: Server):
    """Who typed a line behind his `/reload` and is sent to another dimension before the packs are read has it done there; who leaves has not, and the
    log says so. And a line that has nothing to do with packs is done while they are still being read."""
    a = _packs_op(srv)
    there = [a]
    for name in ("Bob", "Dora"):
        c = srv.client()
        join(c, name)
        c.send("player_loaded")
        there.append(c)
        _packs_hear(*there, ticks=4)
        make_op(srv, c, name)
        _packs_hear(*there, ticks=4)
    _, b, d = there
    since, mark = len(srv.read_log()), len(a.chat)
    _packs_long(srv, "long", 300_000, **{"zz/function/zzz.mcfunction": ["say one"]})
    a.send("chat_command", mc.mc_str("reload"))
    a.send("chat_command", mc.mc_str("schedule function zz:zzz 1000s"))
    d.send("chat_command", mc.mc_str("schedule function zz:zzz 999s"))
    _packs_until(_packs_begun(srv, since), "the pack was being read", a, b, d)
    a.order = []
    b.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Alice 8.5 70 8.5"))
    crossed(a, said=False)
    d.close()
    srv.wait_log("Dora left", since=since, clients=(b,))
    _packs_until(lambda: any(isinstance(m, dict) and m.get("translate") == "commands.schedule.created.function" for m in a.said(mark)), "Alice was answered", a, b)
    # (Or the packs were there before she had left, on a machine that had them read by then: then hers was done, and ahead of that.)
    undone, hers = "Dora has left, and this is not done: /schedule function zz:zzz 999s", "[Dora: Scheduled function"
    _packs_until(lambda: any(line in srv.read_log()[since:] for line in (undone, hers)), "Dora's line had its end", a, b)
    done = srv.read_log()[since:]
    assert undone in done or done.index(hers) < done.index("Dora left"), done
    assert "Loaded 7 functions" in done, done

    # ---- the same pack again: what is said on the console behind it does not wait for its end, where that is further than two seconds (as
    # it is for the build with sanitizers, or beside thirty other servers)
    since = len(srv.read_log())
    srv.console("reload")
    srv.console("schedule function zz:zzz 998s")
    srv.console("say meanwhile")
    srv.wait_log("Scheduled function", since=since, timeout=120, clients=(a, b))
    log = srv.read_log()[since:]
    took = int(re.search(r"slot sources of data packs in (\d+) ms", log)[1])
    assert took < 3000 or log.index("[Server] meanwhile") < log.index("Scheduled function"), (took, log)


@test()
def packs_a_function_names_what_its_pack_holds(srv: Server):
    """`/loot` in a function with a table of the same pack, whose numbers are the pack's too: the line is one as the packs are read, and does it when it
    runs. (In the reading of one pack, not only behind it: nothing of it was there before.)"""
    a = _packs_op(srv)
    _packs_write(srv.world, "p", {
        "my/context_int_provider/three.json": "3",
        "my/loot_table/stones.json": json.dumps({"pools": [{"rolls": "my:three", "entries": [{"type": "minecraft:item", "name": "minecraft:stone"}]}]}),
        "my/function/give.mcfunction": ["loot give @a loot my:stones"]})
    reloaded, scheduled = _packs_ask(a, "reload", "schedule function my:give 1", answers=2)
    assert scheduled["translate"] == "commands.schedule.created.function", (scheduled, srv.read_log())
    until(a, lambda _: sum(s[1] for s in a.slots if s and s[0] == I["kStone"]) == 3, ticks=200)


@test()
def packs_a_command_block_and_a_function_ask(srv: Server):
    """A command block that lists the packs reads the answer when somebody has looked, and counts as many as there were known; what a function
    asks nobody is shown, and no worker looks for it."""
    a = _packs_op(srv)
    _packs_write(srv.world, "p", {"x/function/f.mcfunction": ["datapack list"], "minecraft/tags/function/tick.json": ["x:f"]})
    _packs_ask(a, "reload", "datapack list available", answers=2)
    pos = (4, -58, 4)
    run_command(a, 'setblock %d %d %d command_block{Command:"datapack list enabled"}' % pos)
    run_command(a, "setblock 4 -57 4 redstone_block")
    _packs_until(lambda: "commands.datapack.list.enabled.success" in block_data(srv, pos, "LastOutput"), "the command block was answered", a)
    assert block_data(srv, pos, "SuccessCount") == "1"


@test()
def packs_a_world_that_cannot_be_read_is_not_opened():
    """Which packs are off is in the world's file. One that is there and broken is not taken for none: no pack that somebody has switched off is
    switched on by it."""
    with _PacksWorld() as w:
        _packs_write(w.path, "p", {})
        a = _packs_op(w.start())
        _packs_ask(a, 'datapack disable "file/p"', "datapack list available", answers=2)
        w.stop()
        path = os.path.join(w.path, "world.json")
        with open(path) as f:
            kept = f.read()
        whole = json.loads(kept)
        for broken, says in ((kept[:-20], "world.json cannot be read"), (json.dumps({**whole, "data_packs": {"enabled": "vanilla"}}), "what it says of the data packs")):
            with open(path, "w") as f:
                f.write(broken)
            try:
                w.start()
                raise AssertionError("it was opened")
            except RuntimeError as e:
                assert says in str(e), e
            with open(path) as f:
                assert f.read() == broken, "it was written over"
        with open(path, "w") as f:
            f.write(kept)
        a = _packs_op(w.start())
        assert _packs_ask(a, "datapack list available") == [_packs_list("available", _packs_link("file/p", False))]


@test()
def packs_are_switched_on_and_off_and_stay_so():
    """`/datapack` list, disable, enable at its places, and its errors; which are on, and in what order, is the world's, over a restart;
    a pack that is off stays off, and one that nobody has seen is switched on."""
    with _PacksWorld() as w:
        for name in ("a", "b", "c"):
            _packs_write(w.path, name, {"x/function/which.mcfunction": [f"scoreboard players set {name} n 1"]}, says=f"pack {name}")
        a = _packs_op(w.start(initial_disabled_packs="file/c"))

        def link(name: str, on: bool = True) -> dict:
            return _packs_link(f"file/{name}", on, f"pack {name}")

        assert _packs_ask(a, "datapack list", answers=2) == [_packs_list("enabled", PACKS_VANILLA, link("a"), link("b")),
                                                             _packs_list("available", link("c", False))]
        for line, key, args in (
                ('enable "file/a"', "enable.failed", ["file/a"]), ('disable "file/c"', "disable.failed", ["file/c"]),
                ("enable nothing", "unknown", ["nothing"]), ('enable "file/c" after "file/d"', "unknown", ["file/d"]),
                ('enable "file/c" before "file/c"', "disable.failed", ["file/c"]),
                ("enable minecart_improvements", "enable.failed.no_flags", ["minecart_improvements", "minecraft:minecart_improvements"])):
            assert said_one(a, f"datapack {line}") == failure(tr(f"commands.datapack.{key}", *args)), line
        assert suggestions(a, "/datapack disable ")[2] == ['"file/a"', '"file/b"', "vanilla"]
        assert suggestions(a, "/datapack enable ")[2] == ['"file/c"']

        # ---- off, and on again at a place of its own
        assert _packs_ask(a, 'datapack disable "file/a"', "datapack list enabled", answers=2) == [
            tr("commands.datapack.modify.disable", link("a")), _packs_list("enabled", PACKS_VANILLA, link("b"))]
        order = ["b"]
        for name, where, at in (("a", "", 1), ("c", ' before "file/a"', 1)):
            order.insert(at, name)
            assert _packs_ask(a, f'datapack enable "file/{name}"{where}', "datapack list enabled", answers=2) == [
                tr("commands.datapack.modify.enable", link(name)), _packs_list("enabled", PACKS_VANILLA, *map(link, order))], order
        for name, where, places in (("a", " first", ["a", None, "b", "c"]), ("b", " last", ["a", None, "c", "b"]),
                                    ("c", ' after "file/a"', ["a", "c", None, "b"])):
            _packs_ask(a, f'datapack disable "file/{name}"', f'datapack enable "file/{name}"{where}', answers=2)
            assert _packs_ask(a, "datapack list enabled") == [_packs_list("enabled", *(link(p) if p else PACKS_VANILLA for p in places))], places
        _packs_ask(a, 'datapack disable "file/b"', "datapack list enabled", answers=2)
        w.stop()

        with open(os.path.join(w.path, "world.json")) as f:
            kept = json.load(f)["data_packs"]
        assert kept == {"enabled": ["file/a", "file/c", "vanilla"], "disabled": ["file/b", *PACKS_BUILT_IN]}, kept
        _packs_write(w.path, "new", {}, says="pack new")
        shutil.rmtree(os.path.join(w.path, "datapacks", "a"))
        a = _packs_op(w.start())
        assert _packs_ask(a, "datapack list", answers=2) == [_packs_list("enabled", link("c"), PACKS_VANILLA, link("new")),
                                                             _packs_list("available", link("b", False))]
        assert "Missing data pack file/a" in w.srv.read_log()


@test()
def packs_are_made_by_a_command(srv: Server):
    """`/datapack create`: a folder with a pack.mcmeta that says what was typed, off until somebody switches it on; a name that no folder
    may have, and one that there is already."""
    a = _packs_op(srv)
    said = {"text": "Mine", "bold": 1}
    assert _packs_ask(a, 'datapack create mine {text:"Mine",bold:true}') == [tr("commands.datapack.create.success", "mine")]
    with open(os.path.join(srv.world, "datapacks", "mine", "pack.mcmeta")) as f:   # (as Gson writes it with an indent of two)
        made = f.read()
    assert made == json.dumps({"pack": {"description": {"text": "Mine", "bold": True}, **PACKS_META}}, indent=2), made
    assert os.path.isdir(os.path.join(srv.world, "datapacks", "mine", "data"))
    assert _packs_ask(a, "datapack list available") == [_packs_list("available", _packs_link("file/mine", False, said))]
    os.makedirs(os.path.join(srv.world, "datapacks", "no_pack"))
    for name, why in (("mine", "already_exists"), ("no_pack", "already_exists"), ("Mine", "invalid_name"), ('".."', "invalid_name"), ('"a/b"', "invalid_name"),
                      ("con.txt", "invalid_full_name"), ("a.", "invalid_full_name")):
        assert _packs_ask(a, f'datapack create {name} "x"') == [failure(tr(f"commands.datapack.create.{why}", name.strip('"')))], name


@test()
def packs_in_an_archive_are_read():
    """A .zip is a pack as a folder is, whether what is in it is deflated or not; one that cannot be read is passed over, and the log says
    so."""
    with _PacksWorld() as w:
        os.makedirs(os.path.join(w.path, "datapacks"))
        at = os.path.join(w.path, "datapacks", "counting.zip")
        with zipfile.ZipFile(at, "w", zipfile.ZIP_DEFLATED) as z:
            z.writestr("pack.mcmeta", json.dumps({"pack": {"description": "a pack", **PACKS_META}}), zipfile.ZIP_STORED)
            for path, what in PACKS_COUNTING.items():
                z.writestr("data/" + path, _packs_text(path, what))
        with open(at, "rb") as f, open(os.path.join(w.path, "datapacks", "half.zip"), "wb") as half:
            half.write(f.read()[:-30])
        a = _packs_op(w.start())
        assert _packs_ask(a, "datapack list enabled") == [_packs_list("enabled", PACKS_VANILLA, _packs_link("file/counting.zip", True))]
        assert _packs_score(a, "loads") == 1 and _packs_score(a, "ticks") > 0
        assert "Failed to open pack" in w.srv.read_log()


@test()
def packs_schedule_runs_a_function_at_its_time_over_a_restart_too():
    """`/schedule`: at the tick it says and not before, once however often it was put off with `replace` and as often as it was with
    `append`, a tag's functions all of them; `clear`; its errors; from another dimension by the overworld's time; and what waits when
    the server stops is run when its time comes."""
    with _PacksWorld() as w:
        _packs_write(w.path, "p", {"a/function/f.mcfunction": ["scoreboard players add f n 1"], "a/function/g.mcfunction": ["scoreboard players add g n 1"],
                                   "a/function/again.mcfunction": ["scoreboard players add again n 1", "schedule function a:again 3t"],
                                   "a/function/macro.mcfunction": ["$say $(what)"], "a/tags/function/both.json": ["a:g", "a:f"]})
        a = _packs_op(w.start())
        run_command(a, "scoreboard objectives add n dummy")
        for holder in ("f", "g", "again"):
            run_command(a, f"scoreboard players set {holder} n 0")
        run_command(a, "tick freeze")
        now = _packs_time(a)
        assert said_one(a, "schedule function a:f 10t") == tr("commands.schedule.created.function", "a:f", 10, now + 10)
        assert said_one(a, "schedule function a:f 1s") == tr("commands.schedule.created.function", "a:f", 20, now + 20)   # in its place
        assert said_one(a, "schedule function a:f 5 append") == tr("commands.schedule.created.function", "a:f", 5, now + 5)
        assert said_one(a, "schedule function #a:both 6") == tr("commands.schedule.created.tag", "a:both", 6, now + 6)
        assert _packs_ask(a, "execute in minecraft:the_nether run schedule function a:again 7") == [
            tr("commands.schedule.created.function", "a:again", 7, now + 7)]
        counts = []
        for steps in (4, 1, 1, 1, 2, 1, 9, 1):
            step_game(a, steps)
            counts.append((_packs_score(a, "f"), _packs_score(a, "g"), _packs_score(a, "again")))
        assert counts == [(0, 0, 0), (1, 0, 0), (2, 1, 0), (2, 1, 1), (2, 1, 1), (2, 1, 2), (2, 1, 5), (3, 1, 5)], counts

        for line, why in (("function a:f 0", tr("commands.schedule.same_tick")), ("function a:none 5", tr("arguments.function.unknown", "a:none")),
                          ("function a:macro 5", tr("commands.schedule.macro")), ("clear a:f", tr("commands.schedule.cleared.failure", "a:f"))):
            assert said_one(a, f"schedule {line}") == failure(why), line
        for ticks in (100, 200, 300):
            run_command(a, f"schedule function a:g {ticks} append")
        assert suggestions(a, "/schedule clear ")[2] == ["a:again", "a:g"]
        assert suggestions(a, "/schedule function a:")[2] == ["a:again", "a:f", "a:g", "a:macro"]
        assert suggestions(a, "/schedule function #")[2] == ["#a:both"]
        assert said_one(a, "schedule clear a:g") == tr("commands.schedule.cleared.success", 3, "a:g")
        assert said_one(a, "schedule clear a:again") == tr("commands.schedule.cleared.success", 1, "a:again")

        run_command(a, "schedule function a:f 400")
        run_command(a, "schedule function #a:both 1400")
        due = _packs_time(a) + 400
        w.stop()
        with open(os.path.join(w.path, "world.json")) as f:
            kept = json.load(f)["scheduled_events"]
        assert kept == [{"trigger_time": due, "id": "a:f", "function": "a:f"}, {"trigger_time": due + 1000, "id": "#a:both", "function": "a:both", "tag": True}], kept
        a = _packs_op(w.start(tick_rate=20))        # (few ticks go by before the game stands)
        run_command(a, "tick freeze")
        left = due - _packs_time(a)
        assert 1 < left <= 400 and _packs_score(a, "f") == 3, left
        run_command(a, "tick rate 1000")
        run_command(a, f"tick step {left - 1}")
        until(a, lambda _: _packs_time(a) == due - 1, ticks=4000)
        assert _packs_score(a, "f") == 3, "ahead of its time"
        step_game(a, 1)
        assert _packs_score(a, "f") == 4 and _packs_score(a, "g") == 1


@test()
def packs_of_a_vanilla_world_are_what_they_were():
    """An import takes which packs are on out of level.dat (DataPacks), and what `/schedule` had put off out of
    data/minecraft/scheduled_events.dat."""
    import gzip
    with _PacksWorld() as w:
        anvil_world(w.path)
        version = mc.META["world_version"]
        with open(os.path.join(w.path, "level.dat"), "wb") as f:
            f.write(gzip.compress(anvil_named({"Data": {
                "DataVersion": version, "LevelName": "by hand", "version": 19133, "Time": mc.Long(1000),
                "spawn": {"dimension": "minecraft:overworld", "pos": mc.IntArray([4, -60, 4]), "yaw": mc.Float(0.0), "pitch": mc.Float(0.0)},
                "DataPacks": {"Enabled": ["file/b", "vanilla"], "Disabled": ["file/off"]}}})))
        with open(os.path.join(w.path, "data", "minecraft", "scheduled_events.dat"), "wb") as f:
            f.write(gzip.compress(anvil_named({"DataVersion": version, "data": {"events": [
                {"trigger_time": mc.Long(900), "id": "x:f", "callback": {"type": "minecraft:function", "id": "x:f"}},
                {"trigger_time": mc.Long(1 << 40), "id": "#x:t", "callback": {"type": "minecraft:function_tag", "id": "x:t"}},
                {"trigger_time": mc.Long(5), "id": "bad", "callback": {"type": "minecraft:other", "id": "x:f"}}]}})))
        for name in ("b", "off", "seen_never"):
            _packs_write(w.path, name, {"x/function/f.mcfunction": ["scoreboard objectives add n dummy", "scoreboard players add f n 1"]} if name == "b" else {})
        a = _packs_op(w.start(start_timeout=60))
        assert _packs_ask(a, "datapack list", answers=2) == [
            _packs_list("enabled", _packs_link("file/b", True), PACKS_VANILLA, _packs_link("file/seen_never", True)),
            _packs_list("available", _packs_link("file/off", False))]
        assert _packs_score(a, "f") == 1, "what was due while nobody ran it"
        w.stop()
        with open(os.path.join(w.path, "world.json")) as f:
            assert json.load(f)["scheduled_events"] == [{"trigger_time": 1 << 40, "id": "#x:t", "function": "x:t", "tag": True}]


PACKS_LEVELS = {"a/function/owners.mcfunction": ["whitelist add Bob"], "a/function/masters.mcfunction": ["scoreboard players add x n 1"],
                "a/function/all.mcfunction": ["list"], "minecraft/tags/function/load.json": [{"id": "a:owners", "required": False}]}


def _packs_there(a: Client, *names: str) -> list:
    """Which of these functions there are."""
    said = _packs_ask(a, *(f"schedule function a:{name} 1000s" for name in names), answers=len(names))
    return [name for name, m in zip(names, said) if m.get("translate") == "commands.schedule.created.function"]


@test()
def packs_an_owners_line_is_run_where_functions_may_do_that():
    """`function-permission-level` is what the lines of a function may do, whoever runs it: with 4 what `minecraft:load` holds, and what was
    put off - run with a gamemaster's rights, both -, does what an administrator's line says."""
    with _PacksWorld() as w:
        _packs_write(w.path, "p", PACKS_LEVELS)
        a = _packs_op(w.start(function_permission_level=4))
        assert _packs_there(a, "owners", "masters", "all") == ["owners", "masters", "all"]
        until(a, lambda _: said_one(a, "whitelist list") == tr("commands.whitelist.list", 1, "Bob"), ticks=200)
        run_command(a, "whitelist remove Bob")
        assert said_one(a, "whitelist list") == tr("commands.whitelist.none")
        run_command(a, "schedule function a:owners 1")
        until(a, lambda _: said_one(a, "whitelist list") == tr("commands.whitelist.list", 1, "Bob"), ticks=200)


@test()
def packs_a_line_that_asks_for_more_than_functions_may_is_none():
    """...with 1 not even what a gamemaster may is a line of a function: it is not there, and the log says at which line. (With 2, which is
    what there is without the key, an administrator's is not: whatever holds it is not there, and what else a tag holds is.)"""
    for level, there in ((1, ["all"]), (None, ["masters", "all"])):
        with _PacksWorld() as w:
            _packs_write(w.path, "p", PACKS_LEVELS)
            a = _packs_op(w.start(**({"function_permission_level": level} if level else {})))
            assert _packs_there(a, "owners", "masters", "all") == there, level
            assert said_one(a, "whitelist list") == tr("commands.whitelist.none")
            log = w.srv.read_log()
            for name in {"owners", "masters", "all"} - set(there):
                assert f"Failed to load function a:{name}: Whilst parsing command on line 1: Unknown or incomplete command" in log, (level, name, log)


@test()
def packs_that_ask_with_every_tick_hold_nobody_up():
    """A function that asks what packs there are with every tick is answered behind who types: a line waits for what was asked before it."""
    with _PacksWorld() as w:
        _packs_write(w.path, "p", {"x/function/f.mcfunction": ["datapack list"], "minecraft/tags/function/tick.json": ["x:f"]})
        a = _packs_op(w.start())
        for _ in range(3):
            assert _packs_ask(a, "reload", "datapack list enabled", answers=2) == [
                tr("commands.reload.success"), _packs_list("enabled", PACKS_VANILLA, _packs_link("file/p", True))]
        w.srv.typed()


@test()
def packs_that_hold_what_nobody_knows_are_read():
    """Of what vanilla knows nothing of - tags of `blocks`, as that folder was called once, a folder of somebody's own - nothing is said, and what a
    pack holds beside it is there. (Every kind that vanilla reads is read: there is none to be named in the log.)"""
    with _PacksWorld() as w:
        _packs_write(w.path, "p", {"x/tags/item/a.json": [], "x/tags/item/deep/b.json": [], "x/tags/blocks/c.json": [], "x/anything/e.json": "{}",
                                   "x/function/f.mcfunction": []})
        a = _packs_op(w.start())
        log = w.srv.read_log()
        assert "Found new data pack file/p" in log and "does not read yet" not in log and "x/anything" not in log and "blocks" not in log, log
        assert said_one(a, "schedule function x:f 1000")["translate"] == "commands.schedule.created.function"


@test()
def packs_cost_a_player_nothing_it_may_not(srv: Server):
    """Who is no operator has none of these commands; and what is not a pack in the folder of packs is no mistake."""
    os.makedirs(os.path.join(srv.world, "datapacks", "nothing"))
    a = _packs_op(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    settle(a, b)
    for line in ("reload", "datapack list", "schedule clear a:f"):
        assert run_command(b, line)["said"][0] == failure(tr("command.unknown.command")), line
    assert _packs_ask(a, "datapack list", answers=2) == [_packs_list("enabled", PACKS_VANILLA), _packs_list("available")]
