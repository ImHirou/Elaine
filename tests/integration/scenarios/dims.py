# SPDX-License-Identifier: GPL-3.0-or-later
# What a server leaves out of itself (docs/conventions/options.md; docs/config.md): the nether and the end, everything while nobody
# is on (pause-when-empty-seconds), what comes to the disk (saving.world, saving.players).

DIMS_NETHER, DIMS_END, DIMS_OVERWORLD = "minecraft:the_nether", "minecraft:the_end", "minecraft:overworld"


def _dims_threads(srv: Server) -> list | None:
    """The names of the server's threads that tick a dimension, but for those that every world of this run has more
    (--more-dimensions); None where the system does not say (Windows)."""
    tasks = f"/proc/{srv.proc.pid}/task"
    if not os.path.isdir(tasks):
        return None
    names = []
    for task in os.listdir(tasks):
        with open(f"{tasks}/{task}/comm") as f:
            names.append(f.read().strip())
    names = [n for n in names if n.startswith("tick-")]
    more = {n.replace("more:", "tick-") for n in MORE_DIMENSIONS}
    assert more <= set(names), names
    return sorted(set(names) - more)


def _dims_files(directory: str) -> dict:
    """Every file under a directory: {its path in there: its bytes}."""
    out = {}
    for at, _, names in os.walk(directory):
        for name in names:
            with open(os.path.join(at, name), "rb") as f:
                out[os.path.relpath(os.path.join(at, name), directory)] = f.read()
    return out


def _dims_time(srv: Server) -> int:
    """The game time, by a question on the console."""
    since = len(srv.read_log())
    srv.console("time query gametime")
    return int(re.search(r"The game time is (\d+) tick", srv.wait_log(" tick(s)", since=since)[since:]).group(1))


def _dims_typed(srv: Server, line: str, answer: str) -> None:
    """A line on the console, and what it is answered with."""
    since = len(srv.read_log())
    srv.console(line)
    srv.wait_log(answer, since=since)


def _dims_stands(srv: Server) -> int:
    """No tick passes: the game time, five times the same. (Each question is a loop: a server that runs says five numbers.)"""
    times = {_dims_time(srv) for _ in range(5)}
    assert len(times) == 1, times
    return times.pop()


def _dims_world_json(world: str, **changed) -> dict:
    """What the world's file says - with these of its keys as they are here, from now on."""
    path = os.path.join(world, "world.json")
    with open(path) as f:
        meta = json.load(f)
    if changed:
        meta.update(changed)
        with open(path, "w") as f:
            json.dump(meta, f)
    return meta


def _dims_dies(c: Client) -> None:
    c.send("chat_command", mc.mc_str("kill @s"))
    pass_ticks((c,), lambda _: c.death_message is not None)
    c.mark_chat_read()


def _dims_goes_nowhere(a: Client, x: int, z: int, block: str) -> None:
    """She steps into a block of a portal and is where she was, for thirty ticks, and so is what lies in it. (In creative mode, which
    a portal takes in the first of its ticks.)"""
    run_command(a, f"setblock {x} -60 {z} {block}")
    run_command(a, f"summon item {x}.5 -60 {z}.5 {{Item:{{id:\"minecraft:stone\",count:1}},PickupDelay:32767s}}")
    go_to(a, x, z)
    mark = len(a.respawns)
    collect(a, ticks=30)
    assert len(a.respawns) == mark, a.respawns[mark:]
    assert of_type(a, "kItem"), "the item is gone where nothing is"
    run_command(a, "kill @e[type=item]")
    assert not of_type(a, "kItem")


@test(options={"dimensions.nether": "false"})
def dims_a_server_without_the_nether_knows_of_none(srv: Server):
    """dimensions.nether=false: no thread of it runs, the login does not name it, a command that does is told that there is no such
    dimension and none offers it; a fire in a frame of obsidian is a fire, and a portal that is there takes nobody. The end is what it
    was: named, offered, and one goes there and back."""
    a, put, hit, hold = block_start(srv)
    b = srv.client()
    jb = join(b, "Bob")
    a.expect("player_info_update")
    assert jb["login"]["dimensions"] == [DIMS_OVERWORLD, DIMS_END, *MORE_DIMENSIONS], jb["login"]
    assert _dims_threads(srv) in (None, ["tick-overworld", "tick-the_end"]), _dims_threads(srv)
    b.close()
    a.expect("player_info_remove")

    assert said_one(a, f"execute in {DIMS_NETHER} run list") == failure(tr("argument.dimension.invalid", DIMS_NETHER))
    assert suggestions(a, "/execute in ") == (12, 0, [DIMS_OVERWORLD, DIMS_END, *MORE_DIMENSIONS])
    assert suggestions(a, "/execute in minecraft:the_") == (12, 14, [DIMS_END])

    B = mc.BLOCK
    said_one(a, "gamerule minecraft:fire_spread_radius_around_player 0")
    hold(0, "kFlintAndSteel", 1)
    go_to(a, 5, 7)
    inside = nether_frame(a, 4, 4, 2, 3)
    got = hit((5, -61, 4))
    assert got.get((5, -60, 4)) == B["kFire"] and not {B["kNetherPortal"], B["kNetherPortal"] + 1} & set(got.values()), got
    # ...nor in the air of a frame, where flint and steel would light a portal and no fire can stand.
    got = hit((4, -58, 4), face=5)
    assert all(got.get(p, AIR) == AIR for p in inside[2:]), got
    _dims_goes_nowhere(a, 14, 14, "nether_portal[axis=z]")

    got = cross_over(a, f"execute in {DIMS_END} run tp @s 0.5 80 0.5")
    assert got["respawn"]["dimension"] == DIMS_END, got["respawn"]
    got = cross_over(a, f"execute in {DIMS_OVERWORLD} run tp @s 8.5 -60 8.5")
    assert got["respawn"]["dimension"] == DIMS_OVERWORLD, got["respawn"]


@test(options={"dimensions.nether": "false", "dimensions.end": "false"})
def dims_a_server_of_the_overworld_alone(srv: Server):
    """dimensions.end=false as well: the overworld is all there is. Twelve eyes make an end portal still, as they do on a vanilla
    server that has no such level (EnderEyeItem.useOn asks for none), and it leads nowhere (EndPortalBlock.getPortalDestination:
    "if (newLevel == null) return null"). What speaks of the whole server - who is on, a clock, the weather, a rule - does without
    the others."""
    a, put, hit, hold = block_start(srv)
    b = srv.client()
    jb = join(b, "Bob")
    a.expect("player_info_update")
    assert jb["login"]["dimensions"] == [DIMS_OVERWORLD, *MORE_DIMENSIONS], jb["login"]
    assert _dims_threads(srv) in (None, ["tick-overworld"]), _dims_threads(srv)
    b.close()
    a.expect("player_info_remove")
    for level in (DIMS_NETHER, DIMS_END):
        assert said_one(a, f"execute in {level} run list") == failure(tr("argument.dimension.invalid", level))
    assert suggestions(a, "/execute in ") == (12, 0, [DIMS_OVERWORLD, *MORE_DIMENSIONS])
    assert said_one(a, "time of minecraft:the_end set 700") == tr("commands.time.set.absolute", DIMS_END, 700)
    assert said_one(a, "gamerule minecraft:mob_griefing false") == tr("commands.gamerule.set", "mob_griefing", "false")
    assert said_one(a, "list") == tr("commands.list.players", 1, 500, player_name("Alice"))
    assert run_command(a, "kill @e[type=cow]")["said"], "whom a selector names in no place is asked of the one there is, at once"

    hold(0, "kEnderEye", 64)
    end_frames(a, 3, -60, 30)
    put((4, -60, 29), "end_portal_frame[facing=south]")
    go_to(a, 4, 27)
    got = hit((4, -60, 29))
    inner = [(x, -60, z) for x in range(3, 6) for z in range(30, 33)]
    assert {got.get(p) for p in inner} == {mc.BLOCK["kEndPortal"]}, got
    _dims_goes_nowhere(a, 14, 14, "end_portal")


@test()
def dims_what_a_dimension_kept_is_there_again():
    """A world goes on without the nether and has it again: its chunks, its game time and the world's spawn, which lies there, are on
    the disk as they were, byte for byte. A player who was there comes back at the overworld's own spawn, with all that he had, and
    when he dies he comes back there, told of nothing that is missing; his place to come back to is in the nether, and is when it is
    there again."""
    world = tempfile.mkdtemp(prefix="world-dims-")
    nether = os.path.join(world, "chunks", "minecraft", "the_nether")
    srv = None
    try:
        srv = Server(EXE, world=world)
        b = srv.client()
        join(b, "Bob")
        b.send("player_loaded")
        settle(b)
        make_op(srv, b, "Bob")
        cross_over(b, f"execute in {DIMS_NETHER} run tp @s 40.5 90 40.5")
        run_command(b, "setblock 40 89 40 gold_block")
        said = said_one(b, "spawnpoint @s 40 90 40")
        assert said["translate"] == "commands.spawnpoint.success.single" and said["with"][5] == DIMS_NETHER, said
        assert run_command(b, "setworldspawn 8 90 8")["said"][0]["with"][-1] == DIMS_NETHER
        give(b, 36, mc.ITEM["kDiamond"], 5)
        settle(b)
        b.close()
        srv.wait_log("Bob left the game")
        assert srv.stop() == 0, srv.read_log()
        srv = None
        files, before = _dims_files(nether), _dims_world_json(world)
        assert files and before["time"]["games"][DIMS_NETHER] > 0 and before["spawn_dimension"] == DIMS_NETHER, before

        srv = Server(EXE, world=world, options={"dimensions.nether": "false"})
        srv.wait_log(f"the world's spawn is in {DIMS_NETHER}, which this server does not have")
        b = srv.client()
        j = join(b, "Bob")
        assert j["login"]["dimension"] == DIMS_OVERWORLD and j["teleport"]["pos"] == SPAWN, (j["login"], j["teleport"])
        assert j["spawn"][0] == DIMS_OVERWORLD, j["spawn"]
        assert f"Bob was in {DIMS_NETHER}, which this server does not have" in srv.read_log()
        b.send("player_loaded")
        settle(b)
        assert b.slots[36][:2] == (mc.ITEM["kDiamond"], 5), b.slots[36]
        make_op(srv, b, "Bob")
        _dims_dies(b)
        back = come_back(b)
        assert (b.respawns[-1]["dimension"], back["teleport"]["pos"]) == (DIMS_OVERWORLD, SPAWN), (b.respawns[-1], back["teleport"])
        assert "game_event" not in back["order"][:-1], ("nobody says that his place is no more", back["order"])
        b.send("player_loaded")
        settle(b)
        b.close()
        srv.wait_log("Bob left the game")
        assert srv.stop() == 0, srv.read_log()
        srv = None
        after = _dims_world_json(world)
        assert _dims_files(nether) == files
        assert after["time"]["game"] > before["time"]["game"], "the overworld went on"
        for key in ("spawn", "spawn_dimension", "spawn_angle"):
            assert after[key] == before[key], (key, after)
        assert after["time"]["games"][DIMS_NETHER] == before["time"]["games"][DIMS_NETHER], after["time"]

        srv = Server(EXE, world=world)
        c, b = srv.client(), srv.client()
        assert join(c, "Carol")["login"]["dimension"] == DIMS_NETHER, "the world's spawn is where it was"
        j = join(b, "Bob")
        assert j["login"]["dimension"] == DIMS_OVERWORLD and j["teleport"]["pos"] == SPAWN, "he is where he was last"
        c.close()
        b.send("player_loaded")
        srv.wait_log("Carol left the game")
        pass_ticks((b,), lambda got: any(name == "player_info_remove" for _, name, _ in got))
        make_op(srv, b, "Bob")
        cross_over(b, f"execute in {DIMS_NETHER} run tp @s 40.5 90 40.5")
        assert b.block_at((40, 89, 40)) == mc.BLOCK["kGoldBlock"], b.block_at((40, 89, 40))
        cross_over(b, f"execute in {DIMS_OVERWORLD} run tp @s 8.5 -60 8.5")
        _dims_dies(b)
        back = come_back(b)
        assert (b.respawns[-1]["dimension"], back["teleport"]["pos"]) == (DIMS_NETHER, (40.5, 90.1, 40.5)), (b.respawns[-1], back["teleport"])
        assert srv.stop() == 0, srv.read_log()
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test(pause_when_empty_seconds=1)
def dims_an_empty_server_stands_and_wakes(srv: Server):
    """MinecraftServer.tickServer: with nobody on for pause-when-empty-seconds the world is saved and time stands still - and no thread
    of a dimension wakes. What is typed on the console is done all the same, in either dimension, and no tick passes for it; a sprint
    goes through its ticks, and the server stands again behind it; whoever comes finds what was done, and time goes on. (A block is set
    where a chunk is loaded and nowhere else, there as on a vanilla server - BlockPosArgument.getLoadedBlockPos: "if
    (!level.hasChunkAt(pos)) throw ERROR_NOT_LOADED" -, and that is where she was a moment ago: of either dimension.)"""
    paused = "Server empty for 1 seconds, pausing"
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    cross_over(a, f"execute in {DIMS_NETHER} run tp @s 8.5 71 8.5")
    cross_over(a, f"execute in {DIMS_OVERWORLD} run tp @s 8.5 -60 8.5")
    settle(a)
    first = _dims_time(srv)
    settle(a, ticks=10)
    assert _dims_time(srv) >= first + 10, "while somebody is on it runs"
    since = len(srv.read_log())
    a.close()
    srv.wait_log(paused, since=since)
    at = _dims_stands(srv)
    # Saved: world.json has the time at which it stands. (A worker writes it: it is waited for.)
    deadline = time.time() + 30
    while True:
        kept = _dims_world_json(srv.world)["time"]["game"]
        if kept == at:
            break
        assert time.time() < deadline, (kept, at)
        time.sleep(0.02)

    _dims_typed(srv, "setblock 8 -60 4 gold_block", "Changed the block at 8, -60, 4")
    _dims_typed(srv, f"execute in {DIMS_NETHER} run setblock 8 70 8 gold_block", "Changed the block at 8, 70, 8")
    # ...and one that waits for somebody else's answer - the profile server's, who refuses here - has it, and nobody has to come for that.
    _dims_typed(srv, "fetchprofile name Nobody", "profile for name Nobody")
    assert _dims_stands(srv) == at, "a line of the console is no tick"
    if _dims_threads(srv) is not None:
        def woken() -> list:
            out = []
            for task in sorted(os.listdir(f"/proc/{srv.proc.pid}/task")):
                with open(f"/proc/{srv.proc.pid}/task/{task}/status") as f:
                    lines = dict(line.split(":", 1) for line in f if ":" in line)
                if lines["Name"].strip().startswith("tick-"):
                    out.append((lines["Name"].strip(), lines["voluntary_ctxt_switches"].strip()))
            return out
        # (What the last lines set going - chunks that were asked for - is over when nobody wakes for forty ticks.)
        for _ in range(100):
            before = woken()
            time.sleep(40 * srv.tick)
            if woken() == before:
                break
        else:
            raise AssertionError(f"they never sleep: {woken()}")
        time.sleep(100 * srv.tick)
        assert woken() == before, (before, woken())

    since = len(srv.read_log())
    srv.console("tick sprint 40")
    srv.wait_log("Sprint completed", since=since)
    srv.wait_log(paused, since=since)
    later = _dims_stands(srv)
    assert later >= at + 40, (at, later)

    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    assert a.block_at((8, -60, 4)) == mc.BLOCK["kGoldBlock"], a.block_at((8, -60, 4))
    now = _dims_time(srv)
    assert now >= later
    settle(a, ticks=10)
    assert _dims_time(srv) >= now + 10
    cross_over(a, f"execute in {DIMS_NETHER} run tp @s 8.5 71 8.5")
    assert a.block_at((8, 70, 8)) == mc.BLOCK["kGoldBlock"], a.block_at((8, 70, 8))


@test()
def dims_a_server_that_stands_stops():
    """`stop` typed while nobody is on and nothing ticks, and a signal then: the server saves what was typed meanwhile, and leaves
    with 0."""
    world = tempfile.mkdtemp(prefix="world-dims-")
    srv = None
    try:
        for x, by_console in ((8, True), (9, False)):
            srv = Server(EXE, world=world, pause_when_empty_seconds=1)
            srv.wait_log("Server empty for 1 seconds, pausing")
            _dims_typed(srv, f"setblock {x} -60 4 gold_block", f"Changed the block at {x}, -60, 4")
            if by_console:
                srv.console("stop")
                srv.proc.wait(timeout=30)
            assert srv.stop() == 0, srv.read_log()
            assert "world saved" in srv.read_log(), srv.read_log()
        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Alice")
        assert [a.block_at((x, -60, 4)) for x in (8, 9)] == [mc.BLOCK["kGoldBlock"]] * 2
        assert srv.stop() == 0, srv.read_log()
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test(heavy=True, pause_when_empty_seconds=1, generate_nether_and_end="true", level_seed=1)
def dims_another_dimension_answers_while_the_server_stands(srv: Server):
    """A line of the console that is another dimension's to carry out, on a server that is paused: what that one's workers find for it -
    where a fortress is - is said, and what it tells the whole server - where the world's spawn is - everybody knows: whoever is new
    comes there, and is the first who does."""
    srv.wait_log("Server empty for 1 seconds, pausing")
    _dims_typed(srv, f"execute in {DIMS_NETHER} run locate structure minecraft:fortress", "The nearest minecraft:fortress is at")
    _dims_typed(srv, f"execute in {DIMS_NETHER} run setworldspawn 8 90 8", "Set the world spawn point to 8, 90, 8")
    _dims_stands(srv)
    a = srv.client()
    assert join(a, "Alice")["login"]["dimension"] == DIMS_NETHER


@test(pause_when_empty_seconds=1)
def dims_a_frozen_server_stands_and_is_joined(srv: Server):
    """A game that is frozen is paused as one that runs: `tick freeze`, and nobody is on. A login that is turned away wakes nothing - and
    the ban that turns it away was typed while it stood. Who is let in finds the game frozen as it was, and what it steps are its ticks."""
    _dims_typed(srv, "tick freeze", "The game is frozen")
    srv.wait_log("Server empty for 1 seconds, pausing")
    at = _dims_stands(srv)
    _dims_typed(srv, "ban Carol", "Banned Carol")
    _access_refused(srv, "Carol")
    assert _dims_stands(srv) == at
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a, ticks=10)
    assert a.tick_frozen is True and _dims_time(srv) == at, (a.tick_frozen, at)
    make_op(srv, a, "Alice")
    step_game(a, 5)
    assert _dims_time(srv) == at + 5
    since = len(srv.read_log())
    a.close()
    srv.wait_log("Server empty for 1 seconds, pausing", since=since)
    assert _dims_stands(srv) == at + 5
    _access_refused(srv, "Carol")
    b = srv.client()
    join(b, "Bob")
    since = len(srv.read_log())
    srv.console("tick unfreeze")
    srv.wait_log("The game is running", since=since)
    settle(b, ticks=10)
    assert _dims_time(srv) >= at + 15


@test()
def dims_what_a_player_brings_from_a_dimension_that_is_gone():
    """A player who sat on somebody in the nether, with a map of it in hand, joins a server that has none: they come to the world's spawn
    together, and what the mount keeps by its clock is as long ago there as it was. The map is what it was: nobody draws on it, nobody
    is on it, and a copy that is locked on a table is of the nether too. On a server that has the nether again both are its own: whoever
    carries them there is on them."""
    world = tempfile.mkdtemp(prefix="world-dims-")
    srv = None

    def shows(number: int) -> int:
        """The dimension that a map's file says it shows, by its index (server/items/maps.hpp)."""
        with open(os.path.join(world, "maps", f"{number}.bin"), "rb") as f:
            return f.read(12)[11]
    try:
        Server(EXE, world=world).stop()
        # (The nether is forty-nine thousand ticks behind.)
        _dims_world_json(world, time={**_dims_world_json(world)["time"], "game": 50000, "games": {DIMS_NETHER: 1000, DIMS_END: 1000}})
        srv = Server(EXE, world=world)
        b = srv.client()
        join(b, "Bob")
        b.send("player_loaded")
        b.ignore.add("block_changed_ack")
        settle(b)
        make_op(srv, b, "Bob")
        cross_over(b, f"execute in {DIMS_NETHER} run tp @s 8.5 70 8.5")
        run_command(b, "fill 0 69 0 15 69 15 netherrack")
        restocked = 700
        run_command(b, f"summon villager 8.5 70 8.5 {{NoAI:1b,LastRestock:{restocked}L}}")
        run_command(b, "ride @s mount @e[type=villager,limit=1,distance=..9]")
        give(b, 36, I["kMap"])
        hold(b, 0)
        use_empty_map(b, 1)
        settle(b)
        hold(b, 1)              # (a creative player keeps the empty one: the map is beside it)
        pass_ticks((b,), lambda _: 0 in b.maps and b.maps[0]["marks"] and any(b.maps[0]["colors"]))
        run_command(b, "clear @s minecraft:map")
        settle(b, ticks=40)     # (drawn: a sixteenth of its columns a tick)
        b.close()
        srv.wait_log("Bob left the game")
        assert srv.stop() == 0, srv.read_log()
        srv = None
        assert shows(0) == 1
        left = _dims_world_json(world)["time"]["games"][DIMS_NETHER]
        assert 1000 < left < 40000

        srv = Server(EXE, world=world, options={"dimensions.nether": "false"})
        since = _dims_time(srv)
        b = srv.client()
        j = join(b, "Bob")
        b.send("player_loaded")
        b.ignore.add("block_changed_ack")
        assert j["login"]["dimension"] == DIMS_OVERWORLD, j["login"]
        pass_ticks((b,), lambda _: any(e.passengers == [b.entity_id] for e in of_type(b, "kVillager").values()))
        (villager,) = of_type(b, "kVillager").values()
        assert math.dist(villager.pos, SPAWN) < 2.0, villager.pos
        by = _dims_time(srv)
        make_op(srv, b, "Bob")
        now = int(_entity_tag(b, "@e[type=villager,limit=1,distance=..9]", "LastRestock").rstrip("L"))
        assert since <= now + (left - restocked) <= by, ("as long ago as it was when the nether was left", now, since, by, left)
        run_command(b, "ride @s dismount", ticks=6)

        pass_ticks((b,), lambda _: 0 in b.maps and any(b.maps[0]["colors"]))
        drawn = bytes(b.maps[0]["colors"])
        slot = next(k for k in range(36, 45) if b.slots[k] and b.slots[k][0] == I["kFilledMap"])
        hold(b, slot - 36)
        settle(b, ticks=40)
        assert bytes(b.maps[0]["colors"]) == drawn and not b.maps[0]["marks"], ("nobody is there to draw it, or to be on it", b.maps[0]["marks"])
        menu_click(b, slot, 0, PICKUP)
        menu_click(b, 44, 0, PICKUP)
        give(b, 43, I["kGlassPane"])
        settle(b)
        go_to(b, 8, 8)
        open_station(b, "kCartographyTable")
        w = b.window
        menu_click(b, inv(w, 44), 0, QUICK_MOVE)
        menu_click(b, inv(w, 43), 0, QUICK_MOVE)
        settle(b)
        assert w["slots"][2] == (I["kFilledMap"], 1, {"kMapId": 0, "kMapPostProcessing": 0}), w["slots"][:3]
        menu_click(b, 2, 0, QUICK_MOVE)
        pass_ticks((b,), lambda _: 1 in b.maps and any(b.maps[1]["colors"]))
        assert bytes(b.maps[1]["colors"]) == drawn and b.maps[1]["locked"] is True, b.maps[1]["locked"]
        close_window(b)
        run_command(b, "give @s minecraft:filled_map[minecraft:map_id=0]")      # (the table took it for the copy)
        settle(b)
        b.close()
        srv.wait_log("Bob left the game")
        assert srv.stop() == 0, srv.read_log()
        srv = None
        assert (shows(0), shows(1)) == (1, 1)

        srv = Server(EXE, world=world)
        b = srv.client()
        join(b, "Bob")
        b.send("player_loaded")
        settle(b)
        make_op(srv, b, "Bob")
        pass_ticks((b,), lambda _: all(k in b.maps and bytes(b.maps[k]["colors"]) == drawn for k in (0, 1)))
        assert not b.maps[0]["marks"] and not b.maps[1]["marks"]
        cross_over(b, f"execute in {DIMS_NETHER} run tp @s 8.5 70 8.5")
        b.send("player_loaded")
        pass_ticks((b,), lambda _: all(len(b.maps[k]["marks"] or []) == 1 for k in (0, 1)))
        assert srv.stop() == 0, srv.read_log()
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def dims_where_a_world_begins_whose_spawn_is_left_out():
    """The world's spawn is in the nether, and the server has none: the overworld says where it begins. Whoever types /setworldspawn there
    has set it, be it to the very place where it stood in: from then on the file has that. And a world over nothing - an import -
    begins where its files have a chunk with a block to stand on, the nearest to the numbers the spawn has: nobody who is new falls out
    of it."""
    world = tempfile.mkdtemp(prefix="world-dims-")
    nowhere = {"spawn": [1608, 90, 8], "spawn_angle": [0.0, 0.0], "spawn_dimension": DIMS_NETHER}
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Alice")
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        run_command(a, "tp 1608.5 -60 8.5", ticks=6)
        a.sync_chunks(2)
        a.close()
        srv.wait_log("Alice left the game")
        assert srv.stop() == 0, srv.read_log()
        flat = _dims_world_json(world, **nowhere)["generator"]

        srv = Server(EXE, world=world, options={"dimensions.nether": "false"})
        b = srv.client()
        assert join(b, "Bob")["teleport"]["pos"] == SPAWN
        b.send("player_loaded")
        settle(b)
        make_op(srv, b, "Bob")
        assert said_one(b, "setworldspawn 8 -60 8")["with"][:3] == [8, -60, 8]
        assert srv.stop() == 0, srv.read_log()
        kept = _dims_world_json(world)
        assert (kept["spawn"], kept["spawn_dimension"]) == ([8, -60, 8], DIMS_OVERWORLD), kept

        # Nothing where the files have nothing, and of them only those about her second place: chunks from 96 on.
        chunks = os.path.join(world, "chunks", "minecraft", "overworld")
        there = [name for name in os.listdir(chunks) if name.endswith(".rgn")]
        assert "r.3.0.rgn" in there and len(there) > 1, there
        for name in there:
            if name != "r.3.0.rgn":
                os.unlink(os.path.join(chunks, name))
        _dims_world_json(world, generator={**{k: v for k, v in flat.items() if k != "layers"}, "type": "void", "sea_level": 63}, **nowhere)
        srv = Server(EXE, world=world, options={"dimensions.nether": "false"})
        srv.wait_log("the world begins at 16")
        c = srv.client()
        x, y, z = join(c, "Carol")["teleport"]["pos"]
        assert 1600 <= x < 1616 and y == -60.0 and 0 <= z < 16, (x, y, z)
        assert srv.stop() == 0, srv.read_log()
        kept = _dims_world_json(world)
        assert (kept["spawn"], kept["spawn_dimension"]) == ([1608, 90, 8], DIMS_NETHER), kept
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def dims_two_servers_run_one_world_and_write_nothing():
    """saving.world=false, saving.players=false: two servers over one directory at once. Each has the world as the disk has it and
    changes its own: what was built is there when its chunk comes back, on that server and no other. Whoever comes is new. A server
    that would write the world is kept out meanwhile, and keeps such a one out. And when all have stopped, everything in the
    directory is as it was. With saving.players on what is kept of players is one server's: it has them as they were, and a second that
    would keep them too is told what to do about it. Where there is no session.lock nobody makes one, and the log says that nobody
    holds the world."""
    world = tempfile.mkdtemp(prefix="world-dims-")
    gold, dirt = mc.BLOCK["kGoldBlock"], mc.BLOCK["kDirt"]
    reads = {"saving.world": "false", "saving.players": "false"}
    running = []

    def start(**args) -> Server:
        running.append(Server(EXE, world=world, chunk_unload_seconds=1, **args))
        return running[-1]

    def refused(why: str = "is in use by another server", **args) -> None:
        try:
            start(**args)
        except RuntimeError as e:
            assert why in str(e), e
        else:
            raise AssertionError(f"a second server took the world: {args}")
    try:
        srv = start()
        a = srv.client()
        join(a, "Alice")
        a.send("player_loaded")
        settle(a)
        give(a, 36, mc.ITEM["kDiamond"], 5)
        _dims_typed(srv, "setblock 8 -60 4 gold_block", "Changed the block at 8, -60, 4")
        _dims_typed(srv, "tp Alice 5.5 -60 5.5", "Teleported Alice")
        refused(options=reads)
        a.close()
        srv.wait_log("Alice left the game")
        assert srv.stop() == 0, srv.read_log()
        before = _dims_files(world)
        assert any(name.endswith(".rgn") for name in before) and any("playerstate" in name for name in before), sorted(before)

        one, two = start(options=reads), start(options=reads)
        for s in (one, two):
            assert "it is read and never written, and whoever comes is new" in s.read_log(), s.read_log()
        refused()
        a, b = one.client(), two.client()
        for c in (a, b):
            j = join(c, "Alice")
            assert j["teleport"]["pos"] == SPAWN and c.slots[36] is None, (j["teleport"], c.slots[36])
            assert c.block_at((8, -60, 4)) == gold
            c.send("player_loaded")
            settle(c)
        _dims_typed(one, "setblock 8 -60 4 dirt", "Changed the block at 8, -60, 4")
        until(a, lambda told: told == {(8, -60, 4): dirt})
        assert collect(b) == {}, "nobody on the other server is told of it"
        give(a, 36, mc.ITEM["kDiamond"], 7)
        settle(a, b)
        since = len(one.read_log())
        a.close()
        one.wait_log(" left the world, 0 are loaded (overworld)", since=since)
        a = one.client()
        j = join(a, "Alice")
        assert a.block_at((8, -60, 4)) == dirt, "what was changed is kept for as long as the server runs"
        assert j["teleport"]["pos"] == SPAWN and a.slots[36] is None, "...and nothing of a player"
        c = two.client()
        join(c, "Carol")
        assert c.block_at((8, -60, 4)) == gold, "the other server's is its own"
        for s in (one, two):
            assert s.stop() == 0, s.read_log()
        assert _dims_files(world) == before

        one = start(options={"saving.world": "false"})
        refused("or keeps nothing of players (saving.players=false)", options={"saving.world": "false"})
        two = start(options=reads)
        a = one.client()
        join(a, "Alice")
        assert a.slots[36][:2] == (mc.ITEM["kDiamond"], 5), a.slots[36]
        for s in (one, two):
            assert s.stop() == 0, s.read_log()
        srv = start()       # (and it is one again that a server may run)
        assert srv.stop() == 0, srv.read_log()

        os.unlink(os.path.join(world, "session.lock"))
        one = start(options=reads)
        assert "has no session.lock" in one.read_log(), one.read_log()
        assert one.stop() == 0, one.read_log()
        assert not os.path.exists(os.path.join(world, "session.lock"))
    finally:
        for s in running:
            s.stop()
        shutil.rmtree(world, ignore_errors=True)
