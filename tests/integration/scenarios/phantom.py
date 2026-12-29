# SPDX-License-Identifier: GPL-3.0-or-later
# The phantom, and what sends it (src/server/mobs/mob_phantom.cpp, spawner_phantoms.cpp).

PHANTOM_SIZE = mc._constants("entities.hpp", "phantom")["kIdSize"]
PHANTOM_BITE = 1039     # LevelEvent.SOUND_PHANTOM_BITE
PHANTOM_ONE = "@e[type=phantom,limit=1]"


def _phantom_heard(c: Client, mark: int, name: str) -> list:
    """Where each of these sounds was heard since."""
    return [s[2] for s in c.sounds[mark:] if s[0] == mc.SOUND[name]]


def _phantom_player(srv: Server) -> Client:
    """Alice in survival, by night, with no phantom about yet - and as whole as she can be."""
    a = monster_start(srv)
    run_command(a, "tick rate 1000")        # (its ticks are counted, one step at a time)
    change_mode(a, "gamemode survival")
    settle(a)
    assert a.health == 20.0, a.health
    return a


@test()
def phantom_is_as_large_as_its_tag_says(srv: Server):
    """Phantom.setPhantomSize: nought to sixty-four; whoever sees it is told, a selector with a box finds it as far as it reaches, and it
    hits by six and its size - but one that is of size nought from the first, by the two of any monster."""
    a = monster_start(srv)
    x, y, z = SPAWN
    rows = [("", 0, 2.0), ("size:0", 0, 2.0), ("size:3", 3, 9.0), ("size:64", 64, 70.0), ("size:2147483647", 64, 70.0), ("size:-5", 0, 2.0)]
    for i, (said, size, hits) in enumerate(rows):
        e = _mob(a, "kPhantom", f"summon phantom {x} {y + 20} {z} {{NoAI:1b,Tags:[p{i}]{',' if said else ''}{said}}}")
        assert e.data.get(PHANTOM_SIZE, (0, 0))[1] == size, (said, e.data)
        one = f"@e[tag=p{i},limit=1]"
        assert _entity_tag(a, one, "size") == str(size), said
        assert _attribute(a, [e], "attack_damage base get") == [hits], said
        # Nine tenths of a block wide, and a tenth and a half of that more for each: how far to its side a box finds it.
        half = 0.45 * (1 + 0.15 * size)
        for off, found in ((half - 0.1, True), (half + 0.1, False)):
            # (A selector's box is a block wide: from there on.)
            got = said_one(a, f"data get entity @e[tag=p{i},x={x + off:.4f},y={y + 20.1:.4f},z={z},dx=0,dy=0,dz=0,limit=1] size")
            assert (got != failure(tr("argument.entity.notfound.entity"))) == found, (said, off, got)
        run_command(a, f"kill {one}")
        step_game(a, 21)


@test()
def phantom_is_found_as_far_as_it_reaches(srv: Server):
    """Whoever looks for it about a place finds it where only the edge of it is there (Game::grew_wider): a block goes nowhere where one
    of size sixty-four is, four blocks and more from its middle - and it does where one of size nought is, and where the large one was.
    And one that rests is about again as lava comes under that edge (Game::wake_near)."""
    a = monster_start(srv)
    x, y, z = SPAWN
    give(a, 36, I["kStone"], 16)
    hold(a, 0)
    at, under = (4, math.floor(y), math.floor(z)), (4, math.floor(y) - 1, math.floor(z))
    for seq, (size, placed) in enumerate(((0, True), (64, False), (None, True))):
        if size is not None:
            _mob(a, "kPhantom", f"summon phantom {x} {y} {z} {{NoAI:1b,size:{size}}}")
        click(a, under, 1, seq=9100 + seq)
        got = collect(a).get(at, AIR)
        assert got == (mc.BLOCK["kStone"] if placed else AIR), (size, got)
        run_command(a, "setblock %d %d %d air" % at)
        run_command(a, "kill @e[type=phantom]")
        step_game(a, 21)

    _mob(a, "kPhantom", f"summon phantom {x + 12} {y} {z} {{NoAI:1b,size:64}}")
    step_game(a, 100)
    assert _entity_tag(a, PHANTOM_ONE, "Health") == "20.0f"
    run_command(a, f"setblock 16 {at[1]} {at[2]} lava")
    step_game(a, 3)
    assert _entity_tag(a, PHANTOM_ONE, "Health") == "16.0f", "it lies in lava, and does not mind"


@test()
def phantom_comes_out_of_a_spawner_where_it_fits(srv: Server):
    """BaseSpawner.serverTick: "mob.checkSpawnObstruction(level)" of the mob its tag has been read into - so by the size that says. A hen
    hangs a block and a half beside the place: in the way of one of size twenty, and not of one of size nought."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    run_command(a, "difficulty normal")
    run_command(a, "summon chicken 18.0 -50 9.5 {NoAI:1b}")

    def spawner(at: str, size: int) -> None:
        run_command(a, f"setblock {at} spawner{{Delay:1s,MinSpawnDelay:4000s,MaxSpawnDelay:4000s,SpawnCount:1s,SpawnData:{{entity:"
                       f'{{id:"minecraft:phantom",NoAI:1b,size:{size},Pos:[16.5d,-50.0d,9.5d]}},custom_spawn_rules:{{}}}}}}')

    spawner("15 -61 6", 20)
    collect(a, ticks=10)
    assert not of_type(a, "kPhantom")
    spawner("13 -61 6", 0)
    collect(a, ticks=10)
    (one,) = of_type(a, "kPhantom").values()
    assert tuple(one.spawned[0]) == (16.5, -50.0, 9.5), one.spawned
    run_command(a, "setblock 13 -61 6 air")
    run_command(a, "kill @e[type=!player]")
    collect(a, ticks=30)
    assert [e.data.get(PHANTOM_SIZE, (0, 0))[1] for e in of_type(a, "kPhantom").values()] == [20], "nobody is in the way now"


@test()
def phantom_carries_higher_the_larger_it_is(srv: Server):
    """EntityDimensions.scale: the point somebody sits on goes with its size. A chicken on one of size ten sits two and a half times
    as high over it as on one of size nought - less what is under the chicken itself, which is the same on both."""
    a = monster_start(srv)
    x, y, z = SPAWN
    high = {}
    for size in (0, 10):
        run_command(a, f"summon phantom {x} {y + 20} {z} {{NoAI:1b,size:{size},Tags:[carries],Passengers:[{_one('chicken')}]}}")
        step_game(a, 1)
        high[size] = _lies(a, "@e[type=chicken,limit=1]")[1] - (y + 20)
        run_command(a, "kill @e[type=!player]")
        step_game(a, 21)
        run_command(a, "kill @e[type=item]")
    # (Its PASSENGER point is 0.3375 up.)
    assert abs((high[10] - high[0]) - 0.3375 * 1.5) < 1e-5, high


@test()
def phantom_comes_down_and_bites(srv: Server):
    """It takes a player it may attack for its target, circles over them, and swoops (PhantomAttackStrategyGoal: heard), bites - two
    points on normal, of one of size nought - and is up again (PhantomSweepAttackGoal: the level event of its bite); and again, once
    it has looked about for somebody anew. Who is given everything is no target: it circles, and nobody hears it swoop."""
    a = _phantom_player(srv)
    x, y, z = SPAWN
    mark = len(a.sounds)
    change_mode(a, "gamemode creative")
    e = _mob(a, "kPhantom", f"summon phantom {x + 4} {y + 12} {z}")
    assert _entity_tag(a, PHANTOM_ONE, "anchor_pos") == f"[I; {math.floor(x + 4)}, {math.floor(y) + 17}, {math.floor(z)}]"
    places = []
    for _ in range(30):
        step_game(a, 10)
        places.append(e.pos)
    assert not _phantom_heard(a, mark, "kEntityPhantomSwoop") and not [v for v in a.level_events if v[0] == PHANTOM_BITE]
    assert all(p[1] > y + 2 and math.hypot(p[0] - x - 4, p[2] - z) < 48 for p in places), places
    assert len({p[:1] for p in places}) > 20, "it stands in the air"

    change_mode(a, "gamemode survival")
    events = len(a.level_events)
    assert _until(a, lambda: a.health < 20.0, 600), "nobody was bitten"
    assert a.health == 18.0, a.health
    assert len(_phantom_heard(a, mark, "kEntityPhantomSwoop")) >= 1
    bites = [v for v in a.level_events[events:] if v[0] == PHANTOM_BITE]
    assert len(bites) == 1 and math.dist(bites[0][1], (x, y, z)) < 5, bites
    swoops = len(_phantom_heard(a, mark, "kEntityPhantomSwoop"))
    assert _until(a, lambda: e.pos[1] > y + 6, 200), "it is up again"
    assert _until(a, lambda: len(_phantom_heard(a, mark, "kEntityPhantomSwoop")) > swoops, 500), "it swoops once and never again"


@test()
def phantom_is_scared_of_a_cat(srv: Server):
    """PhantomSweepAttackGoal.canContinueToUse: a cat within sixteen blocks of it as it begins to come down hisses at it, and it lets
    be whom it was after. The same place without the cat, and it bites. (The cat does not think, and hangs where it is put: as near to
    a phantom that is higher up by then as to one that is on its way down.)"""
    a = _phantom_player(srv)
    x, y, z = SPAWN
    KINDS = ("kEntityCatHiss", "kEntityCatRoyalHiss", "kEntityBabyCatHiss")
    for more, hiss in (("", KINDS[1]), (",Age:-20000", KINDS[2])):       # (of its own sound variant; a kitten's is every kitten's)
        cat = _mob(a, "kCat", f'summon cat {x + 2} {y + 14} {z} {{NoAI:1b,sound_variant:"minecraft:royal"{more}}}')
        mark = len(a.sounds)
        _mob(a, "kPhantom", f"summon phantom {x} {y + 10} {z}")
        assert _until(a, lambda: _phantom_heard(a, mark, "kEntityPhantomSwoop"), 100), "it never swooped"
        step_game(a, 6)         # (a goal is asked in every other tick)
        heard_of = {kind: _phantom_heard(a, mark, kind) for kind in KINDS}
        assert [kind for kind in KINDS if heard_of[kind]] == [hiss], heard_of
        assert all(math.dist(at, cat.pos) < 0.2 for at in heard_of[hiss]), (heard_of, cat.pos)
        step_game(a, 20)
        assert a.health == 20.0 and not [v for v in a.level_events if v[0] == PHANTOM_BITE]
        run_command(a, "kill @e[type=phantom]")
        run_command(a, "kill @e[type=cat]")
        step_game(a, 21)
    _mob(a, "kPhantom", f"summon phantom {x} {y + 10} {z}")
    assert _until(a, lambda: a.health < 20.0, 400), "...and nor did it bite where there is no cat"


@test()
def phantom_burns_under_the_sun(srv: Server):
    """#burn_in_daylight: by day it is on fire under the open sky, by night it is not."""
    a = monster_start(srv)
    run_command(a, "tick rate 1000")
    x, y, z = SPAWN
    for hour, burns in ((18000, False), (6000, True)):
        run_command(a, f"time set {hour}")
        e = _mob(a, "kPhantom", f"summon phantom {x} {y + 12} {z}")
        on_fire = lambda: bool(e.data.get(D_FLAGS, (0, 0))[1] & 1)      # noqa: E731
        if burns:       # (a draw of one in twenty-five a tick)
            assert _until(a, on_fire, 300), "the sun lets it be"
        else:
            step_game(a, 300)
            assert not on_fire(), "it burns by night"
        run_command(a, "kill @e[type=phantom]")
        step_game(a, 21)


def _phantom_awake(world: str, name: str, ticks: int | None = None) -> int:
    """For how long somebody has not slept, as their file has it (_stats_kept: scenarios/stats.py). `ticks`: that it is so long - in a
    file of version 17, which ends with that number and says nothing else of what they did."""
    path = os.path.join(world, "playerstate", player_file(name))
    kept, at, _, said = _stats_kept(path)
    if ticks is None:
        return said["custom/minecraft:time_since_rest"]
    with open(path, "wb") as f:
        f.write(b"\x11" + kept[1:2] + kept[4:at] + struct.pack(">i", ticks))      # (nor did it say a data version)
    return ticks


@test()
def phantom_time_since_rest_is_kept():
    """Stats.TIME_SINCE_REST, by the players' files: it goes on where it was when a player is back, a tick at a time; who lies down in
    a bed, and who dies, begins again - and neither of them stops the count of a third."""
    world = tempfile.mkdtemp(prefix="world-awake-")
    names = ("Alice", "Bob", "Carol", "Dave")
    srv = None
    try:
        srv = Server(EXE, world=world, gamemode="survival")
        for name in names:
            c = srv.client()
            join(c, name)
            settle(c)
            c.close()
            srv.wait_log(f"{name} left the game")
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        for name in names:
            assert 0 < _phantom_awake(world, name) < 1000, name
            _phantom_awake(world, name, 2147483640 if name == "Dave" else 100000)

        srv = Server(EXE, world=world, gamemode="survival")
        a = srv.client()
        join(a, "Alice")
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        clients = {"Alice": a}
        for name in names[1:]:
            c = clients[name] = srv.client()
            join(c, name)
            c.send("player_loaded")
            for other in clients.values():
                collect(other)          # (who came: its list)
        b, x, y, z = clients["Bob"], *(math.floor(v) for v in SPAWN)
        run_command(a, "time set midnight")
        run_command(a, f"setblock {x} {y} {z + 2} red_bed[facing=south]")
        run_command(a, f"setblock {x} {y} {z + 3} red_bed[facing=south,part=head]")
        click(a, (x, y, z + 2), 1, seq=1, cursor=(0.5, 0.5, 0.5))
        collect(a, ticks=5, teleports=[])           # (she is put on the bed)
        assert a.own_data[D_POSE] == (POSE_T, mc.POSE["kSleeping"]), a.own_data
        srv.console("kill Bob")
        collect(b, ticks=5)
        assert b.death_message is not None
        for name, c in clients.items():
            c.close()
            srv.wait_log(f"{name} left the game")
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
        kept = {name: _phantom_awake(world, name) for name in names}
        assert kept["Alice"] < 50 and kept["Bob"] < 1000 and 100000 < kept["Carol"] < 101000, kept
        assert kept["Dave"] == 2147483647, "the count goes no further than an int, and does not wrap"
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test(heavy=True)
def phantom_comes_for_who_does_not_sleep():
    """PhantomSpawner: once in one to two minutes of a night the phantoms come over a player who has not slept for three days, one to
    four of them on hard, twenty blocks up and more - and not over one who has slept, nor where the rule spawn_phantoms says no.
    (In mushroom fields, which they do not ask about: no other monster comes there, and a night of the plains was full of them.)"""
    world = flat_world_of("mushroom_fields")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Alice")
        a.close()
        srv.wait_log("Alice left the game")
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)

        def night(awake: int, rule: str, most: int) -> list:
            """The phantoms of so many nights' minutes of one who has been awake for so long."""
            nonlocal srv
            _phantom_awake(world, "Alice", awake)
            srv = Server(EXE, world=world, spawn_mobs="true", difficulty="hard")
            c = srv.client()
            join(c, "Alice")
            c.send("player_loaded")
            settle(c)
            make_op(srv, c, "Alice")
            run_command(c, "tick freeze")
            run_command(c, "tick rate 1000")
            if said_one(c, "gamerule spawn_phantoms") != tr("commands.gamerule.query", "spawn_phantoms", rule):
                run_command(c, f"gamerule spawn_phantoms {rule}")
            # (It was night as the last server stopped: some may have come before this one was told to stand still, and by the old rule.)
            run_command(c, "kill @e[type=phantom]")
            step_game(c, 21)
            for _ in range(most):
                run_command(c, "time set 15000")
                step_game(c, 1200)
                if found := list(of_type(c, "kPhantom").values()):
                    break
            # (Or its chunk keeps them, and the next night begins with them.)
            run_command(c, "kill @e[type=phantom]")
            step_game(c, 21)
            c.close()
            srv.wait_log("Alice left the game")
            assert srv.stop() == 0, srv.read_log()
            os.unlink(srv.log.name)
            srv = None
            return found

        # (nextInt(awake) >= 72000: nearly always, of one that is so old. On hard a try fails by the place's difficulty one time in four.)
        came = night(2000000000, "true", 16)
        assert 1 <= len(came) <= 4, came
        assert all(e.spawned[0][1] > SPAWN[1] + 12 and math.hypot(e.spawned[0][0] - SPAWN[0], e.spawned[0][2] - SPAWN[2]) < 24 for e in came), \
            [e.spawned for e in came]
        assert all(e.data.get(PHANTOM_SIZE, (0, 0))[1] == 0 for e in came)
        assert night(1, "true", 5) == [], "who slept yesterday"
        assert night(2000000000, "false", 5) == [], "where the rule says no"
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)
