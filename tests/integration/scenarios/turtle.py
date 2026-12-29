# SPDX-License-Identifier: GPL-3.0-or-later
# The turtle: where it goes and why, its egg and its home, its young (server/mobs/mob_turtle.cpp, server/blocks/eggs.cpp).
D_HAS_EGG, D_LAYING_EGG = mc.TURTLE_DATA["kHasEgg"], mc.TURTLE_DATA["kLayingEgg"]
# A turtle on land goes a block in sixty ticks (its speed of 0.25 is held near its least, TurtleMoveControl): one of a speed of
# one goes a tenth of a block a tick. And one of none still creeps (its least on the ground is 0.06), a block in 360.
QUICK_TURTLE = 'attributes:[{id:"minecraft:movement_speed",base:1d}]'
YOUNG_TURTLE = "Age:-24000"


def turtle_start(srv: Server) -> Client:
    """monster_start, and what dies leaves nothing: a turtle's seagrass goes into the hand of who stands near, and leads the next."""
    a = monster_start(srv)
    run_command(a, "gamerule minecraft:mob_drops false")
    return a


def _turtle(a: Client, at: tuple, *more: str):
    return _mob(a, "kTurtle", f"summon turtle {at[0]} {at[1]} {at[2]} {{{','.join(more)}}}")


def _home(x: int, y: int, z: int) -> str:
    return f"home_pos:[I;{x},{y},{z}]"


def _turtle_shows(e, key: int) -> bool:
    return e.data.get(key) == (BOOL, True)


def _runs_within(a: Client, mobs: list, ticks: int, done=None, by: int = 1) -> list:
    """What of its goals each of these is told to run in some of so many ticks - fewer, if `done` says so before. `by`: asked with
    every so many of them (what runs for longer than that is not missed)."""
    ran = [set() for _ in mobs]
    for _ in range(0, ticks, by):
        step_game(a, by)
        for i, e in enumerate(mobs):
            ran[i].update(_running(a, e))
        if done and done():
            break
    return ran


@test()
def test_turtle_comes_to_seagrass(srv: Server):
    """A turtle's goals, as registerGoals adds them; and it comes to who holds seagrass (#turtle_food), and to nothing else."""
    a = monster_start(srv)
    x, y, z = SPAWN
    one = _turtle(a, (x + 6, y, z), QUICK_TURTLE)
    give(a, 36, I["kWheat"])
    give(a, 37, I["kSeagrass"])
    hold(a, 0)
    (ran,) = _runs_within(a, [one], 20)
    assert _goals_told(a, one) == [
        (0, "TurtlePanicGoal"), (1, "TurtleBreedGoal"), (1, "TurtleLayEggGoal"), (2, "TemptGoal"), (3, "TurtleGoToWaterGoal"),
        (4, "TurtleGoHomeGoal"), (7, "TurtleTravelGoal"), (8, "LookAtPlayerGoal"), (9, "TurtleRandomStrollGoal")], _goals_told(a, one)
    assert "TemptGoal" not in ran, ran
    hold(a, 1)
    settle(a)
    # (Some four blocks at a tenth of one a tick, and what it strolled off before.)
    (ran,) = _runs_within(a, [one], 200, lambda: _flat_distance(one, x, z) < 2.6)
    assert "TemptGoal" in ran and _flat_distance(one, x, z) < 2.6, (ran, one.pos)


@test()
def test_turtle_is_bred_for_an_egg(srv: Server):
    """Two turtles that are fed have no young one: one of them has an egg to lay (TurtleBreedGoal.breed: HAS_EGG), with a little
    experience and no hearts. At home, over sand, it digs for two hundred ticks (LAYING_EGG) - sand flies with every fifth,
    2001, and who listens hears it (entity_action) -, and lays one to four eggs, heard, seen to settle, and told of
    (block_place). It is in no love for having laid: it was bred a moment ago."""
    a = monster_start(srv)
    a.send("debug_subscription_request", mc.debug_subscription_request("kGoalSelectors", "kGameEvents"))
    x, y, z = (math.floor(v) for v in SPAWN)
    run_command(a, f"fill {x + 1} {y - 1} {z - 3} {x + 6} {y - 1} {z + 3} sand")
    ears = (x + 3, y, z + 5)
    run_command(a, "setblock {} {} {} sculk_sensor".format(*ears))      # (somebody who listens)
    pair = [_turtle(a, (x + 3.5, y, z + 0.5 + dz), NO_SPEED, _home(x + 3, y, z), f'Tags:["{tag}"]') for tag, dz in (("one", -1), ("two", 1))]
    give(a, 36, I["kSeagrass"], 5)
    hold(a, 0)
    for e in pair:
        _use_on(a, e, None)
    for tag in ("one", "two"):
        assert _entity_tag(a, f"@e[tag={tag},limit=1]", "InLove") == "600"
    hold(a, 8)
    settle(a)
    mark = len(a.entity_log)
    # BreedGoal: "loveTime >= adjustedTickDelay(60)", of one that is ticked every other tick; and two for its first look.
    bred = _until(a, lambda: any(_turtle_shows(e, D_HAS_EGG) for e in pair), 100)
    assert bred is not None and 56 <= bred <= 66, bred
    (mother,), (other,) = [e for e in pair if _turtle_shows(e, D_HAS_EGG)], [e for e in pair if not _turtle_shows(e, D_HAS_EGG)]
    assert set(of_type(a, "kTurtle")) == {mother.id, other.id}, of_type(a, "kTurtle")
    assert not [entry for entry in a.entity_log[mark:] if entry[0] == "entity_event" and entry[2] == 18], a.entity_log[mark:]
    (orb,) = of_type(a, "kExperienceOrb").values()
    assert 1 <= orb.data[mc.ORB_DATA["kValue"]][1] <= 7, orb.data
    for tag in ("one", "two"):
        assert _entity_tag(a, f"@e[tag={tag},limit=1]", "InLove") == "0"
        assert 5990 < int(_entity_tag(a, f"@e[tag={tag},limit=1]", "Age")) <= 6000

    # It stands on sand: it digs where it is, as soon as it looks.
    a.game_events.clear()
    events = len(a.level_events)
    SAND, EGG = mc.BLOCK["kSand"], mc.BLOCK["kTurtleEgg"]          # (`eggs` 1..4 by three states, `hatch` 0..2)
    assert _until(a, lambda: _turtle_shows(mother, D_LAYING_EGG), 20) is not None, _running(a, mother)
    a.sounds.clear()
    # The count is two behind its first tick, and what is over two hundred lays: two hundred ticks on.
    assert not set(step_game(a, 199)) - {ears} and _turtle_shows(mother, D_LAYING_EGG)
    got = {pos: state for pos, state in step_game(a, 1).items() if pos != ears}
    assert len(got) == 1, got
    ((at, state),) = got.items()
    assert state in (EGG, EGG + 3, EGG + 6, EGG + 9) and at[1] == y and math.dist((at[0] + 0.5, at[2] + 0.5), (mother.pos[0], mother.pos[2])) < 1.0, (at, state)
    assert not _turtle_shows(mother, D_HAS_EGG) and not _turtle_shows(mother, D_LAYING_EGG), mother.data
    dug = [e for e in a.level_events[events:] if e[0] == DESTROY_BLOCK]
    assert len(dug) == 40 and {e[2] for e in dug} == {SAND}, dug         # (at 5, 10 .. 200)
    assert (2012, at, 15, False) in a.level_events[events:], a.level_events[events:]
    laid = [s for s in a.sounds if s[0] == mc.SOUND["kEntityTurtleLayEgg"]]
    assert len(laid) == 1 and laid[0][1] == 4 and laid[0][3] == f32(0.3) and 0.9 <= laid[0][4] <= 1.1, a.sounds      # (SoundSource.BLOCKS)
    told = [(event, tuple(math.floor(v) for v in where)) for event, where in a.game_events]
    assert [e for e in told if e[0] == mc.GAME_EVENT["kBlockPlace"]] == [(mc.GAME_EVENT["kBlockPlace"], at)], told
    assert sum(event == mc.GAME_EVENT["kEntityAction"] for event, _ in told) == 40, told
    tag = "one" if mother is pair[0] else "two"
    assert _entity_tag(a, f"@e[tag={tag},limit=1]", "has_egg") == "0b" and _entity_tag(a, f"@e[tag={tag},limit=1]", "InLove") == "0"

    # A silent one digs and lays as well, and nobody hears either: 2014 in the place of 2001, and no TURTLE_LAY_EGG.
    run_command(a, "kill @e[type=!player]")
    setblock(a, at, "air")
    step_game(a, 21)
    mother = _turtle(a, (x + 3.5, y, z + 0.5), NO_SPEED, _home(x + 3, y, z), "has_egg:1b,Silent:1b")
    assert _until(a, lambda: _turtle_shows(mother, D_LAYING_EGG), 60) is not None, _running(a, mother)
    a.sounds.clear()
    events = len(a.level_events)
    assert _until(a, lambda: not _turtle_shows(mother, D_LAYING_EGG), 210) is not None and not _turtle_shows(mother, D_HAS_EGG)
    dug = [e[0] for e in a.level_events[events:] if e[0] in (DESTROY_BLOCK, 2014)]
    assert dug == [2014] * 40 and mc.SOUND["kEntityTurtleLayEgg"] not in [s[0] for s in a.sounds], (dug, a.sounds)


@test()
def test_turtle_lays_at_home_on_sand_alone(srv: Server):
    """One that has an egg lays it within nine blocks of its home, and on sand: not on grass, not elsewhere. It is not fed into
    love meanwhile. One that has laid and may be bred is in love for it (TurtleLayEggGoal.tick: setInLoveTime(600))."""
    a = turtle_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    HAS = "has_egg:1b"
    here = _home(x + 2, y, z)
    grass = _turtle(a, (x + 2.5, y, z + 0.5), NO_SPEED, HAS, here)
    assert _turtle_shows(grass, D_HAS_EGG), grass.data
    (ran,) = _runs_within(a, [grass], 20)
    assert "TurtleLayEggGoal" not in ran, ran
    give(a, 36, I["kSeagrass"], 5)
    hold(a, 0)
    _use_on(a, grass, None)
    assert _entity_tag(a, "@e[type=turtle,limit=1]", "InLove") == "0"
    hold(a, 8)
    run_command(a, "kill @e[type=turtle]")
    step_game(a, 22)

    run_command(a, f"fill {x + 1} {y - 1} {z - 6} {x + 4} {y - 1} {z + 6} sand")
    lays = _turtle(a, (x + 2.5, y, z + 0.5), NO_SPEED, HAS, here, 'Tags:["lays"]')
    away = _turtle(a, (x + 2.5, y, z + 5.5), NO_SPEED, HAS, _home(x + 60, y, z))
    # Bred two hundred and one ticks less than five minutes ago: its last tick of that is the one it lays in, and Animal.customServerAiStep
    # asks before it is over.
    bred = _turtle(a, (x + 2.5, y, z - 4.5), NO_SPEED, HAS, _home(x + 2, y, z - 5), "Age:201", 'Tags:["bred"]')
    ran = _runs_within(a, [lays, away], 20, lambda: _turtle_shows(lays, D_LAYING_EGG))
    assert _turtle_shows(lays, D_LAYING_EGG) and "TurtleLayEggGoal" in ran[0], ran
    assert _turtle_shows(bred, D_LAYING_EGG) and _entity_tag(a, "@e[tag=bred,limit=1]", "Age") == "200", bred.data
    assert "TurtleLayEggGoal" not in ran[1] and "TurtleGoHomeGoal" in ran[1], ran
    step_game(a, 200)
    assert not _turtle_shows(lays, D_HAS_EGG) and _turtle_shows(away, D_HAS_EGG) and D_LAYING_EGG not in away.data, (lays.data, away.data)
    # (Of the six hundred the tick that gives them takes one.)
    assert _entity_tag(a, "@e[tag=lays,limit=1]", "InLove") == "599"
    assert not _turtle_shows(bred, D_HAS_EGG), bred.data
    assert [_entity_tag(a, "@e[tag=bred,limit=1]", key) for key in ("Age", "InLove")] == ["0", "0"]


@test()
def test_turtle_goes_home_with_its_egg(srv: Server):
    """One that has an egg goes to its home, wherever that is, until it is within seven blocks of it (TurtleGoHomeGoal) - and from
    nine on it is after sand (TurtleLayEggGoal). One that has none goes home only from over sixty-four blocks off, and a young one
    never. (When it lays there is chance: whenever it has no way it is sent home again, whether it is there or not, for it has an
    egg; what it digs meanwhile adds up.)"""
    a = turtle_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    home = (x + 14, y, z)
    run_command(a, f"fill {home[0] - 1} {y - 1} {z - 8} {home[0] + 2} {y - 1} {z + 8} sand")
    idle = _turtle(a, (x + 2.5, y, z + 0.5), QUICK_TURTLE, _home(*home))
    young = _turtle(a, (x + 2.5, y, z + 3.5), QUICK_TURTLE, YOUNG_TURTLE, "has_egg:1b", _home(*home))
    for ran in _runs_within(a, [idle, young], 60, by=2):
        assert "TurtleGoHomeGoal" not in ran and "TurtleLayEggGoal" not in ran, ran
    run_command(a, "kill @e[type=turtle]")
    step_game(a, 22)

    one = _turtle(a, (x + 2.5, y, z + 0.5), QUICK_TURTLE, "has_egg:1b", _home(*home))
    # Five blocks at a tenth of one a tick - half of all are there in fifty ticks -, by ways that are drawn: some go past it first.
    away = lambda: _flat_distance(one, home[0] + 0.5, home[2] + 0.5)       # noqa: E731
    assert away() == 12.0
    (ran,) = _runs_within(a, [one], 400, lambda: away() < 6.9)
    assert away() < 6.9 and {"TurtleGoHomeGoal", "TurtleLayEggGoal"} <= ran, (away(), ran)


@test()
def test_turtle_goes_to_the_water(srv: Server):
    """A turtle on land goes to water that is two blocks below its feet, grown or young (TurtleGoToWaterGoal looks on that level
    alone: its verticalSearchStart of -1 leads past every other) - and no further than it takes to be in it. One that has
    an egg does not."""
    a = turtle_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    pool = f"{x + 5} {{}} {z - 4} {x + 10} {y - 1} {z + 8}"
    places = [(x + 2.5, y, z + 0.5), (x + 2.5, y, z + 3.5), (x + 2.5, y, z - 2.5)]
    tags = [(QUICK_TURTLE,), (QUICK_TURTLE, YOUNG_TURTLE), (QUICK_TURTLE, "has_egg:1b", _home(x + 2, y, z - 3))]
    run_command(a, "fill " + pool.format(y - 1) + " water")
    herd = [_turtle(a, at, *tag) for at, tag in zip(places, tags)]
    for ran in _runs_within(a, herd, 10):
        assert "TurtleGoToWaterGoal" not in ran, ran
    run_command(a, "kill @e[type=turtle]")
    step_game(a, 22)

    run_command(a, "fill " + pool.format(y - 2) + " water")
    grown, young, laden = herd = [_turtle(a, at, *tag) for at, tag in zip(places, tags)]
    ran = _runs_within(a, herd, 200, lambda: grown.pos[1] < y - 0.3 and young.pos[1] < y - 0.3)
    assert "TurtleGoToWaterGoal" in ran[0] and "TurtleGoToWaterGoal" in ran[1] and "TurtleGoToWaterGoal" not in ran[2], ran
    for e in (grown, young):
        assert e.pos[1] < y - 0.3 and x + 4 < e.pos[0] < x + 11, e.pos
    step_game(a, 2)
    assert "TurtleGoToWaterGoal" not in _running(a, grown) + _running(a, young)


@test()
def test_turtle_travels_the_sea(srv: Server):
    """In the water a turtle travels (TurtleTravelGoal): from place to place in it, and never out of it. One that has an egg does
    not. (It goes nowhere unless the world is there for thirty-four blocks about where it would go: a wide view.)"""
    a = srv.client()
    join(a, "Alice", view=7)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    a.send("debug_subscription_request", mc.debug_subscription_request("kGoalSelectors"))
    x, y, z = (math.floor(v) for v in SPAWN)
    run_command(a, f"fill {x + 2} {y - 3} {z - 16} {x + 34} {y - 1} {z + 16} water")
    middle = (x + 18.5, y - 2, z + 0.5)
    swims = _turtle(a, middle, _home(x + 18, y - 2, z))
    laden = _turtle(a, (x + 18.5, y - 2, z + 6.5), "has_egg:1b", _home(x + 18, y - 2, z + 6))
    was, far = middle, 0.0
    ran = [set(), set()]
    for _ in range(80):
        for i, new in enumerate(_runs_within(a, [swims, laden], 5, by=5)):
            ran[i] |= new
        far = max(far, math.dist(swims.pos, was))
        assert x + 1.5 < swims.pos[0] < x + 35.5 and z - 16.5 < swims.pos[2] < z + 17.5 and y - 3.01 < swims.pos[1] < y, swims.pos
        if far > 6.0:
            break
    # (A fifth of a block a tick within sixteen blocks of its home, on ways of up to sixteen blocks: four hundred ticks.)
    assert far > 6.0 and "TurtleTravelGoal" in ran[0] and "TurtleTravelGoal" not in ran[1], (far, ran)
    assert not ran[0] & {"TurtleRandomStrollGoal", "TurtleGoToWaterGoal"}, ran


@test()
def test_turtle_panics_to_water(srv: Server):
    """A turtle that is hit makes for water within seven blocks (TurtlePanicGoal; other animals look five blocks about them)."""
    a = monster_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    # Six blocks east of it, or seven once she has thrown it back; one block deep, which it does not go to by itself.
    pool = (x + 4, x + 8)
    run_command(a, f"fill {pool[0]} {y - 1} {z - 2} {pool[1]} {y - 1} {z + 9} water")
    one = _turtle(a, (x - 1.5, y, z + 2.5), QUICK_TURTLE)
    step_game(a, 3)
    assert "TurtlePanicGoal" not in _running(a, one)
    a.send_together(("attack", varint(one.id)), ("punch",))
    settle(a)
    assert _until(a, lambda: "TurtlePanicGoal" in _running(a, one), 4) is not None, _running(a, one)
    target = a.debug_values[(one.id, mc.DEBUG_SUBSCRIPTION["kEntityPaths"])]["target"]
    assert pool[0] <= target[0] <= pool[1] and target[1] == y - 1, target
    assert _until(a, lambda: one.pos[1] < y - 0.3, 200) is not None, one.pos


@test()
def test_turtle_grows_up_and_leaves_a_scute(srv: Server):
    """A young turtle that grows up leaves a scute where it stands (Turtle.ageBoundaryReached), unless the game rule mob_drops says
    no; and one whose five minutes after breeding are over does not. A young one is hurt and dies with a voice of its own; on land a grown one is heard now and then,
    a young one is not, and neither is one that swims."""
    a = monster_start(srv)
    BABY, S = mc.AGEABLE_DATA["kBaby"], mc.SOUND
    x, y, z = (math.floor(v) for v in SPAWN)
    young = _turtle(a, (x + 3.5, y, z + 0.5), NO_SPEED, "Age:-5")
    _turtle(a, (x + 3.5, y, z + 4.5), NO_SPEED, "Age:5")
    step_game(a, 4)
    assert young.data[BABY] == (BOOL, True) and not of_type(a, "kItem"), young.data
    step_game(a, 1)
    assert young.data[BABY] == (BOOL, False), young.data
    step_game(a, 5)
    (scute,) = of_type(a, "kItem").values()
    assert scute.data[D_ITEM][1][:2] == (I["kTurtleScute"], 1), scute.data
    assert _flat_distance(scute, x + 3.5, z + 0.5) < 1.5, scute.pos
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    run_command(a, "kill @e[type=item]")        # (what the two left)
    run_command(a, "gamerule minecraft:mob_drops false")
    young = _turtle(a, (x + 3.5, y, z + 0.5), NO_SPEED, "Age:-2")
    step_game(a, 6)
    assert young.data[BABY] == (BOOL, False) and not of_type(a, "kItem"), (young.data, of_type(a, "kItem"))
    run_command(a, "kill @e[type=turtle]")
    step_game(a, 22)

    voices = {S["kEntityTurtleHurt"], S["kEntityTurtleDeath"], S["kEntityTurtleHurtBaby"], S["kEntityTurtleDeathBaby"]}
    for tag, hurt, dies in (("Health:30f", "kEntityTurtleHurt", "kEntityTurtleDeath"), (YOUNG_TURTLE, "kEntityTurtleHurtBaby", "kEntityTurtleDeathBaby")):
        _turtle(a, (x + 3.5, y, z + 0.5), NO_SPEED, tag)
        a.sounds.clear()
        run_command(a, "damage @e[type=turtle,limit=1] 1 minecraft:generic")
        step_game(a, 12)        # (within ten ticks of a blow what takes more is not heard, nor who dies of it: hurtServer)
        run_command(a, "kill @e[type=turtle]")
        step_game(a, 22)
        assert [s[0] for s in a.sounds if s[0] in voices] == [S[hurt], S[dies]], a.sounds

    run_command(a, f"fill {x + 8} {y} {z - 3} {x + 14} {y + 3} {z + 3} glass")
    run_command(a, f"fill {x + 9} {y} {z - 2} {x + 13} {y + 2} {z + 2} water")
    grown = _turtle(a, (x + 3.5, y, z - 5.5), NO_SPEED)
    _turtle(a, (x + 3.5, y, z + 6.5), NO_SPEED, YOUNG_TURTLE)
    _turtle(a, (x + 11.5, y + 1, z + 0.5), NO_SPEED)
    a.ambient_sounds.clear()
    # (A draw of a thousand against the ticks since the last: that nothing is said in three hundred is one run in 10^20.)
    step_game(a, 300)
    said = [s for s in a.ambient_sounds if s[0] == S["kEntityTurtleAmbientLand"]]
    assert said and all(_flat_distance(grown, s[2][0], s[2][2]) < 2.5 for s in said), said


@test()
def test_turtle_has_a_home(srv: Server):
    """Its home is where a turtle was spawned (Turtle.finalizeSpawn), and what its tag says of it - which says where it is put,
    if it says no home (readAdditionalSaveData), which of one that a command puts somewhere is nowhere, 0 0 0; and so it is of
    a young one that an egg makes of a grown one. No number a tag may have for it does any harm."""
    a = turtle_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    home = lambda which: _entity_tag(a, f"@e[type=turtle,{which},limit=1]", "home_pos")      # noqa: E731
    one = _mob(a, "kTurtle", f"summon turtle {x + 3.5} {y} {z + 0.5}")
    assert home("tag=!t") == f"[I; {x + 3}, {y}, {z}]"
    # The egg of its kind on it.
    _use_on(a, one, I["kTurtleSpawnEgg"])
    (young,) = [e for e in of_type(a, "kTurtle").values() if e.id != one.id]
    assert young.data[mc.AGEABLE_DATA["kBaby"]] == (BOOL, True) and home("nbt={Age:-24000}") == "[I; 0, 0, 0]", young.data
    # ...and on the ground.
    run_command(a, "kill @e[type=turtle]")
    step_game(a, 22)
    click(a, (x + 3, y - 1, z + 2), 1, seq=1)
    collect(a)
    assert len(of_type(a, "kTurtle")) == 1 and home("tag=!t") == f"[I; {x + 3}, {y}, {z + 2}]"
    for i, (tag, says) in enumerate((("", "[I; 0, 0, 0]"), ("Pos:[5.5d,-59.0d,-7.5d]", "[I; 5, -59, -8]"), (_home(1, -2, 3), "[I; 1, -2, 3]"),
                                     ("home_pos:[I;1,2]", "[I; 0, 0, 0]"),
                                     (_home(2147483647, -2147483648, 2147483647), "[I; 2147483647, -2147483648, 2147483647]"),
                                     (_home(-2147483648, 2147483647, -2147483648), "[I; -2147483648, 2147483647, -2147483648]"))):
        _turtle(a, (x + 3.5, y, z - 3.5 + 1.5 * i), "has_egg:1b", f'Tags:["t","t{i}"]', *([tag] if tag else []))
        assert home(f"tag=t{i}") == says, (tag, home(f"tag=t{i}"))
    step_game(a, 60)       # (they all go home, wherever that is)
    assert len(of_type(a, "kTurtle")) == 7


@test()
def test_turtle_young_one_is_hunted_on_land(srv: Server):
    """A zombie is after a young turtle that is on land (Turtle.BABY_ON_LAND_SELECTOR) - not after one in the water, and not
    after a grown one."""
    a = monster_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    pit = f"{x + 2} {y - 1} {z - 2} {x + 6} {y - 1} {z + 2}"
    run_command(a, f"fill {pit} water")
    middle = (x + 4.5, y - 1, z + 0.5)
    _turtle(a, middle, NO_SPEED, YOUNG_TURTLE, 'Tags:["y"]')
    _turtle(a, (x + 9.5, y, z + 3.5), NO_SPEED)
    # (Whoever has had no tick is in no water yet, wherever it is - isInWater: "return wasTouchingWater" -, and a zombie looks in the very
    # first of its own, which one that was made before the turtle has before it.)
    step_game(a, 2)
    zombie = _mob(a, "kZombie", f"summon zombie {x + 9.5} {y} {z + 0.5} {{{NO_SPEED},IsBaby:0b}}")

    def attacks(ticks: int) -> bool:
        """Whether the zombie is after somebody within so many ticks. (The young one is kept in the middle, where it is seen over the
        rim.)"""
        for _ in range(0, ticks, 10):
            if "ZombieAttackGoal" in _runs_within(a, [zombie], 10, by=5)[0]:
                return True
            run_command(a, "tp @e[tag=y] {} {} {}".format(*middle))
        return False

    assert not attacks(200)
    # The same without the water. (It looks on every second tick and passes one look in five; the attack asks once in twenty.)
    run_command(a, f"fill {pit} air")
    assert attacks(400)
