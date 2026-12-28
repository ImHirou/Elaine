# SPDX-License-Identifier: GPL-3.0-or-later
# A guardian and an elder guardian, as a client sees them: the beam, the spikes, the elder's curse, what they do out of the water,
# who comes to a monument, what an elder is made as and leaves. (Run in the names of ../run.py.)

GUARDIAN_DATA = mc._constants("entities.hpp", "guardian")       # whether it moves, and whom its beam is on: ["kIdMoving"], ["kIdAttackTarget"]
GUARDIAN_NO_BLOW = "attributes:[" + NO_SPEED_ATTRIBUTE + ',{id:"minecraft:attack_damage",base:0d}]'
GUARDIAN_ELDER_EFFECT = 10      # ClientboundGameEventPacket.GUARDIAN_ELDER_EFFECT


def _guardian_pool(a: Client) -> None:
    """A tank of glass, open above: water of thirteen blocks by seven, three deep, from (11, -60, 5) - and at its far end a column of
    stone that comes up to the water's top, at (22, 8), to stand on."""
    run_command(a, "fill 10 -60 4 24 -58 12 glass")
    run_command(a, "fill 11 -60 5 23 -58 11 water")
    run_command(a, "fill 22 -60 8 22 -58 8 stone")


def _guardian_beam(e) -> int:
    return e.data.get(GUARDIAN_DATA["kIdAttackTarget"], (0, 0))[1]


def _guardian_moves(e) -> bool:
    return e.data.get(GUARDIAN_DATA["kIdMoving"], (0, False))[1]


@test()
def test_guardians_burn_whom_they_look_at(srv: Server):
    """A guardian that sees a survivor more than three blocks off has its beam on them (DATA_ID_ATTACK_TARGET: their id) and is heard
    to (entity event 21, unless it is silent); eighty ticks on, an elder's sixty, it burns them: indirect magic - one, two more on
    hard and two more of an elder, by the difficulty as any mob's hit on a player - and a mob's blow in the same tick, which adds
    what it is harder by (Guardian$GuardianAttackGoal). Its beam goes out where a wall comes between them, and where they come within three
    blocks of it - not an elder's. It is after no cow, nor after who is in creative mode; it is after a squid."""
    a = monster_start(srv)
    _guardian_pool(a)
    TYPE = mc.DAMAGE_TYPE["minecraft:indirect_magic"]
    run_command(a, "effect give @s water_breathing 1000 0 true")

    def back() -> None:
        """Everything as it began: nobody in the water, and she whole and on the column, nine blocks from where one is made."""
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        run_command(a, "tp @s 22.5 -57 8.5")
        run_command(a, "effect give @s instant_health 1 20 true")

    def looks(kind: str, more: str = NO_SPEED):
        """One that has its beam on her: waited for - it looks for somebody on every second tick, one time in five (three hundred
        ticks: a miss is one run in 10^14)."""
        mark = len(a.entity_log)
        e = _mob(a, "k" + "".join(p.capitalize() for p in kind.split("_")), f"summon {kind} 13.5 -59 8.5 {{{more}}}")
        assert _until(a, lambda: _guardian_beam(e) == a.entity_id, 300) is not None, e.data
        assert _events_of(a, e, mark) == ([] if "Silent" in more else [21]), a.entity_log[mark:]
        return e

    # She has everything: none, and a cow that stands there is nobody's prey.
    run_command(a, "tp @s 22.5 -57 8.5")
    cow = _mob(a, "kCow", f"summon cow 17.5 -57 8.5 {{{NO_SPEED},NoGravity:1b}}")
    calm = _mob(a, "kGuardian", f"summon guardian 13.5 -59 8.5 {{{NO_SPEED}}}")
    step_game(a, 80)
    assert _guardian_beam(calm) == 0 and "GuardianAttackGoal" not in _running(a, calm), calm.data
    told = a.debug_values[(calm.id, mc.DEBUG_SUBSCRIPTION["kGoalSelectors"])]
    assert [(priority, name) for priority, _, name in told] == [
        (4, "GuardianAttackGoal"), (5, "MoveTowardsRestrictionGoal"), (7, "RandomStrollGoal"), (8, "LookAtPlayerGoal"),
        (8, "LookAtPlayerGoal"), (9, "RandomLookAroundGoal")], told
    # ...a squid is.
    squid = _mob(a, "kSquid", "summon squid 18.5 -59.5 8.5 {NoAI:1b}")
    assert _until(a, lambda: _guardian_beam(calm) == squid.id, 300) is not None, (
        calm.data, calm.pos, squid.id in a.entities, squid.pos, a.pos if hasattr(a, 'pos') else None, _running(a, calm),
        said_one(a, f"data get entity {_dashed(calm)} Pos"), said_one(a, f"data get entity {_dashed(squid)}"))

    # On a player: by magic alone where its blow is none (min(3 / 2 + 1, 3) of an elder's three on easy, half as much again on hard),
    # and six with it, for the hits of one tick are as much as the hardest of them.
    change_mode(a, "gamemode survival")
    for kind, difficulty, more, burns, takes in (
            ("guardian", "normal", NO_SPEED, 80, 6.0), ("guardian", "normal", GUARDIAN_NO_BLOW, 80, 1.0),
            ("guardian", "hard", GUARDIAN_NO_BLOW + ",Silent:1b", 80, 4.5), ("elder_guardian", "normal", GUARDIAN_NO_BLOW, 60, 3.0),
            ("elder_guardian", "easy", GUARDIAN_NO_BLOW, 60, 2.5)):
        back()
        run_command(a, f"difficulty {difficulty}")
        e = looks(kind, more)
        hits = len(a.damage_events)
        step_game(a, burns - 1)
        assert len(a.damage_events) == hits and _guardian_beam(e) == a.entity_id, (kind, difficulty, a.damage_events[hits:])
        mark = len(a.health_log)
        step_game(a, 1)
        assert [h[:4] for h in a.damage_events[hits:]] == [(a.entity_id, TYPE, e.id, e.id)], (kind, difficulty, a.damage_events[hits:])
        lost = max(was[0] - now[0] for was, now in zip(a.health_log[mark - 1:], a.health_log[mark:]))
        assert abs(lost - takes) < 1e-3, (kind, difficulty, lost)
        # (It is after nobody then, and its goal stops with its next look - unless the look for somebody that comes before that finds
        # her again, one time in five: then its beam stays on her, and burns at once.)
        assert _until(a, lambda: _guardian_beam(e) == 0, 60) is not None, (kind, e.data)
    run_command(a, "difficulty normal")

    # A wall between them, half way there: it is after nobody. And with her two blocks from it - from where it is by now: one
    # that strolled before it saw her has swayed about, by a block at the most -: a guardian is not, an elder is as it was.
    for kind, what, burnt in (("guardian", "wall", False), ("guardian", "near", False), ("elder_guardian", "near", True)):
        back()
        e = looks(kind)
        hits = len(a.damage_events)
        step_game(a, 20)
        run_command(a, "fill 18 -60 5 18 -55 11 stone" if what == "wall" else
                    f"tp @s {e.pos[0] + 1.9} {e.pos[1]} {e.pos[2]}")
        step_game(a, 3)
        assert (_guardian_beam(e) == a.entity_id) is burnt, (kind, what, e.data)
        step_game(a, 60)
        assert (TYPE in [h[1] for h in a.damage_events[hits:]]) is burnt, (kind, what, a.damage_events[hits:])
        if what == "wall":
            run_command(a, "fill 18 -57 5 18 -55 11 air")
            run_command(a, "fill 18 -60 5 18 -58 11 water")


@test()
def test_guardians_prick_who_hits_them(srv: Server):
    """Whoever hits a guardian that is not moving is pricked, two points of thorns (Guardian.hurtServer) - but not for magic, a blast or
    thorns (#avoids_guardian_thorns) -, and whoever hits one that is moving (DATA_ID_MOVING) is not. And one that was hit is off
    somewhere with its stroll's next look (RandomStrollGoal.trigger): four of them, all within ten ticks."""
    a = monster_start(srv)
    _guardian_pool(a)
    THORNS, ids = mc.DAMAGE_TYPE["minecraft:thorns"], mc.DAMAGE_TYPE
    cow = _mob(a, "kCow", f'summon cow 6.5 -60 8.5 {{attributes:[{NO_SPEED_ATTRIBUTE},{{id:"minecraft:max_health",base:100d}}],'
                          'Health:100f,Tags:["cow"]}')
    # (NoAI: one that thinks is off somewhere as soon as it is hit, however slow it is.)
    still = _mob(a, "kGuardian", 'summon guardian 13.5 -60 8.5 {NoAI:1b,Tags:["still"]}')
    step_game(a, 4)

    def hit(tag: str, kind: str) -> list:
        """The cow hits one with so much as a point of this kind: who was hurt by what, whose doing."""
        mark = len(a.damage_events)
        run_command(a, f"damage @e[tag={tag},limit=1] 1 minecraft:{kind} by @e[tag=cow,limit=1]")
        got = [h[:4] for h in a.damage_events[mark:]]
        step_game(a, 21)        # (both can be hurt again)
        return got

    assert not _guardian_moves(still)
    assert hit("still", "mob_attack") == [(cow.id, THORNS, still.id, still.id), (still.id, ids["minecraft:mob_attack"], cow.id, cow.id)]
    assert float(_entity_tag(a, "@e[tag=cow,limit=1]", "Health").rstrip("f")) == 98.0
    for kind in ("magic", "explosion", "thorns"):
        assert hit("still", kind) == [(still.id, ids["minecraft:" + kind], cow.id, cow.id)], kind
    run_command(a, "kill @e[tag=still]")
    step_game(a, 22)

    # (A stroll begins one look in forty by itself, and it looks every second tick: that all of the four go in ten ticks unasked is
    # one run in five thousand. One that finds no place to swim to in all of its looks stays where it is, and is hit once more.)
    pool = [_mob(a, "kGuardian", f'summon guardian {x + 0.5} -59 {z + 0.5} {{Tags:["g{i}"]}}')
            for i, (x, z) in enumerate(((12, 6), (12, 10), (18, 6), (18, 10)))]
    went = set()
    for _ in range(3):
        for i in {0, 1, 2, 3} - went:
            run_command(a, f"damage @e[tag=g{i},limit=1] 1 minecraft:magic")
        for _ in range(10):
            step_game(a, 1)
            went |= {i for i, e in enumerate(pool) if _guardian_moves(e)}
            if len(went) == 4:
                break
        if len(went) == 4:
            break
        step_game(a, 10)        # (it can be hurt again)
    assert went == {0, 1, 2, 3}, went
    # One that is on its way pricks nobody. (It is so while she types: the game stands. And it can be hurt again by then.)
    step_game(a, 20)
    moving = _until(a, lambda: any(map(_guardian_moves, pool)), 600)
    assert moving is not None
    i = next(i for i, e in enumerate(pool) if _guardian_moves(e))
    assert hit(f"g{i}", "mob_attack") == [(pool[i].id, ids["minecraft:mob_attack"], cow.id, cow.id)]
    # ...and all of them come to stand again now and then.
    assert _until(a, lambda: not _guardian_moves(pool[i]), 600) is not None


@test(tick_rate=400)
def test_guardians_elder_tires_who_is_about_it(srv: Server):
    """Once in twelve hundred ticks - where its age and its id come to a multiple of that - an elder guardian gives everybody within
    fifty blocks who is in survival mining fatigue, three levels of it for five minutes, and shows itself to them (game_event 10, whose
    number says whether it is heard: not a silent one's) (ElderGuardian.customServerAiStep, MobEffectUtil.addEffectToPlayersAround):
    him whose fatigue is less than that, not him who has it and more than a minute of it, nor who is further off, nor her in creative
    mode, who stands beside him. And from its first tick on its home is where it was then, sixteen blocks about."""
    a = monster_start(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    run_command(a, "gamemode survival Bob")
    run_command(a, "effect give Bob mining_fatigue 1000 0 true")
    FATIGUE = mc.EFFECT["kMiningFatigue"]
    x, y, z = SPAWN

    def shown() -> list:
        """The elders he was shown since the last time: the number of each event."""
        got = pass_ticks((b,), lambda _: True)
        return [r.f32() for _, name, r in got if name == "game_event" and r.u8() == GUARDIAN_ELDER_EFFECT]

    shown()
    assert b.effects[b.entity_id][FATIGUE][:2] == (0, 20000), b.effects
    # Over his head, where nothing pulls them down (and out of the water no way leads anywhere): forty-nine blocks up, or two
    # blocks too far. The one with the greatest id is the first.
    stay = f"{NO_SPEED},NoGravity:1b,PersistenceRequired:1b"
    elders = [(_mob(a, "kElderGuardian", f'summon elder_guardian {x + dx} {y + up} {z} {{{stay}{more},Tags:["e{i}"]}}'), told)
              for i, (dx, up, more, told) in enumerate(((-3, 49, "", "again"), (0, 49, "", "has it"), (3, 49, ",Silent:1b", "first"), (0, 52, "", "far")))]
    step_game(a, 1)
    assert _entity_tag(a, "@e[tag=e0,limit=1]", "home_radius") == "16"
    assert _entity_tag(a, "@e[tag=e0,limit=1]", "home_pos") == f"[I; {math.floor(x - 3)}, {math.floor(y + 49)}, {math.floor(z)}]"
    ticks, came = 1, []
    for e, told in sorted(elders, key=lambda of: -of[0].id):
        due = 1200 - e.id % 1200
        while ticks < due - 1:
            step_game(a, min(300, due - 1 - ticks))
            ticks += min(300, due - 1 - ticks)
            assert shown() == [], (told, ticks)
        if told == "again":
            run_command(a, "effect clear Bob mining_fatigue")
            assert shown() == [] and FATIGUE not in b.effects[b.entity_id]
        step_game(a, 1)
        ticks += 1
        came.append((told, shown(), b.effects[b.entity_id][FATIGUE][0]))
        if told in ("first", "again"):      # (his own ticks go on: what is left of it by now)
            assert 5900 < b.effects[b.entity_id][FATIGUE][1] <= 6000, b.effects
    assert came == [("far", [], 0), ("first", [0.0], 2), ("has it", [], 2), ("again", [1.0], 2)], came
    # (Nor was she shown one: a `game_event` that comes to her in one of these steps fails it, step_game.)
    assert FATIGUE not in a.effects.get(a.entity_id, {}), a.effects


@test()
def test_guardians_flop_on_land(srv: Server):
    """Out of the water a guardian that stands on the ground is thrown up half a block a tick, again with every landing (Guardian.aiStep):
    one and a quarter blocks up each time, by what falling leaves of that. In water it has all its air at once, where anybody else -
    it, too, on land - has four points more a tick. And with nobody to be after it sinks to the bottom between its strolls."""
    a = monster_start(srv)
    _mob(a, "kGuardian", f'summon guardian 3.5 -60 8.5 {{{NO_SPEED},OnGround:1b,Air:10s,Tags:["land"]}}')
    heights = []
    for tick in range(45):
        step_game(a, 1)
        if tick == 0:
            assert _entity_tag(a, "@e[tag=land,limit=1]", "Air") == "14s"
        heights.append(float(_entity_tag(a, "@e[tag=land,limit=1]", "Pos[1]").rstrip("d")) + 60.0)

    def leap(v: float) -> float:
        up = 0.0
        while v > 0.0:
            up, v = up + v, (v - 0.08) * 0.98
        return up

    # (The first from rest; the others with what gravity gave it as it landed, -0.0784.)
    tops = [now for was, now, then in zip(heights, heights[1:], heights[2:]) if was < now >= then]
    assert len(tops) >= 3 and abs(tops[0] - leap(0.5)) < 1e-6, (tops, heights)
    assert all(abs(top - leap(0.5 - 0.0784)) < 1e-6 for top in tops[1:]), (tops, heights)

    run_command(a, "kill @e[tag=land]")
    _guardian_pool(a)
    _mob(a, "kGuardian", 'summon guardian 13.5 -58.5 8.5 {Air:10s,Tags:["wet"]}')
    step_game(a, 1)
    assert _entity_tag(a, "@e[tag=wet,limit=1]", "Air") == "300s"
    # (Faster by 0.005 a tick, of which it keeps nine tenths: forty-odd ticks from there to the bottom, and more than every other
    # rest between two strolls is as long. One without speed would not do: once it strolls it is never done, for the ways a
    # navigation has to give up go by its speed.)
    assert _until_by(a, lambda: _entity_tag(a, "@e[tag=wet,limit=1]", "Pos[1]") == "-60.0d", 3000, 10)


@test()
def test_guardians_swim_where_they_want_to(srv: Server):
    """A guardian on its way does not sink (Guardian.travelInWater: "if (!isMoving() && getTarget() == null)") - one with no speed, which
    never gets there, hangs where it is but for its sway -, and what takes it up is the velocity its MoveControl gives it
    (GuardianMoveControl.tick): one that lies at the bottom of eight blocks of water, and is hit, is soon off and more than a block
    above it."""
    a = monster_start(srv)
    run_command(a, "fill 11 -60 4 21 -52 14 glass")
    run_command(a, "fill 12 -60 5 20 -53 13 water")

    def hit(tag: str) -> None:
        run_command(a, f"damage @e[tag={tag},limit=1] 1 minecraft:magic")

    # It would be two blocks down in sixty ticks; its sway is less than a quarter of a block. (What it wants may be where it is:
    # then it is done at once, and is asked again.)
    hangs = _mob(a, "kGuardian", f'summon guardian 16.5 -56.5 9.5 {{{NO_SPEED},Tags:["hangs"]}}')
    for _ in range(5):
        run_command(a, "tp @e[tag=hangs] 16.5 -56.5 9.5")
        hit("hangs")
        step_game(a, 12)
        ys = [hangs.pos[1]]
        while _guardian_moves(hangs) and len(ys) <= 60:
            step_game(a, 1)
            ys.append(hangs.pos[1])
        if len(ys) > 60:
            break
    assert len(ys) > 60 and max(ys) - min(ys) < 0.5, ys
    run_command(a, "kill @e[tag=hangs]")

    # (Three in four of the places it can want are two blocks up or more; one hit in thirty points of health a time.)
    goes = _mob(a, "kGuardian", 'summon guardian 16.5 -60 9.5 {Tags:["goes"]}')
    for _ in range(12):
        hit("goes")
        if _until(a, lambda: goes.pos[1] > -58.9, 40) is not None:
            break
    assert goes.pos[1] > -58.9, goes.pos


@test()
def test_guardians_an_elder_stays_and_leaves_a_sponge(srv: Server):
    """An elder guardian out of its egg stays, whoever is about (its constructor: setPersistenceRequired); one of a /summon without a tag has
    loaded one that does not say so, and may go. One that a player kills leaves a wet sponge, for certain; one that nobody killed
    does not."""
    a = monster_start(srv)
    give(a, 36, I["kElderGuardianSpawnEgg"])
    hold(a, 0)
    click(a, (5, -61, 8), 1, seq=77001)
    collect(a)
    (hatched,) = of_type(a, "kElderGuardian").values()
    assert _entity_tag(a, _dashed(hatched), "PersistenceRequired") == "1b"
    summoned = _mob(a, "kElderGuardian", "summon elder_guardian 12.5 -60 8.5")
    assert _entity_tag(a, _dashed(summoned), "PersistenceRequired") == "0b"

    def left() -> list:
        return [e.data[D_ITEM][1][0] for e in of_type(a, "kItem").values() if D_ITEM in e.data]

    run_command(a, f"kill {_dashed(summoned)}")
    step_game(a, 3)
    assert I["kWetSponge"] not in left(), left()
    run_command(a, f"damage {_dashed(hatched)} 100 minecraft:player_attack by Alice")
    step_game(a, 3)
    assert left().count(I["kWetSponge"]) == 1, left()


@test()
def test_guardians_come_to_a_monument():
    """In the box around a monument guardians come by themselves, in the water under a roof (Guardian.checkGuardianSpawnRules,
    Structure.spawnOverrides); in the same water beside it none does."""
    pools = {(3, 0): True, (3, 2): False}
    world = tempfile.mkdtemp(prefix="world-monument-")
    srv = None
    try:
        def opened(**settings) -> Client:
            nonlocal srv
            srv = Server(EXE, world=world, difficulty="normal", **settings)
            c = srv.client()
            join(c, "Alice", view=6)
            c.send("player_loaded")
            settle(c)
            return c

        def closed() -> None:
            nonlocal srv
            assert srv.stop() == 0, srv.read_log()
            os.unlink(srv.log.name)
            srv = None

        a = opened()
        make_op(srv, a, "Alice")
        for cx, cz in pools:
            x, z = cx * 16, cz * 16
            run_command(a, f"fill {x} -60 {z} {x + 15} -55 {z + 15} stone")
            run_command(a, f"fill {x + 1} -60 {z + 1} {x + 14} -56 {z + 14} water")
        closed()
        rewrite_chunk(world, 3, 0, with_structure_boxes(("monument", True, (0, -64, 0), (15, -40, 15))))

        a = opened(spawn_mobs="true")

        def came() -> dict:
            out = {at: [] for at in pools}
            for e in of_type(a, "kGuardian").values():
                out.setdefault((math.floor(e.spawned[0][0]) >> 4, math.floor(e.spawned[0][2]) >> 4), []).append(e.spawned[0])
            return out

        pass_ticks((a,), lambda _: len(came()[(3, 0)]) >= 4, ticks=3000)
        here = came()
        assert set(here) == set(pools) and not here[(3, 2)], here
        assert all(-60 <= y < -56 for _, y, _ in here[(3, 0)]), here
        closed()
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def test_guardians_an_elder_keeps_its_home():
    """An elder guardian comes back with its chunk as it was: its home is where its tag said and as wide, though it is not there -
    one that had been lost would have been made again, sixteen blocks about where it is (ElderGuardian.customServerAiStep) -, and
    it stays."""
    world = tempfile.mkdtemp(prefix="world-elder-")
    srv = None
    try:
        for again in (False, True):
            srv = Server(EXE, world=world, difficulty="normal")
            a = srv.client()
            join(a, "Alice")
            a.send("player_loaded")
            settle(a)
            make_op(srv, a, "Alice")
            if not again:
                run_command(a, "summon elder_guardian 12.5 -60 8.5 {PersistenceRequired:1b,home_radius:9,home_pos:[I;8,-58,3]}")
            settle(a, ticks=10)
            one = "@e[type=elder_guardian,limit=1]"
            assert [_entity_tag(a, one, key) for key in ("home_radius", "home_pos", "PersistenceRequired")] == ["9", "[I; 8, -58, 3]", "1b"]
            assert srv.stop() == 0, srv.read_log()
            os.unlink(srv.log.name)
            srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)
