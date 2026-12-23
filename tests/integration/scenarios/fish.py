# SPDX-License-Identifier: GPL-3.0-or-later
# The fish (src/server/mobs/mob_fish.cpp): a cod, a salmon, a tropical fish, a pufferfish. Run in the names of run.py.

PUFF = mc.PUFFERFISH_DATA["kPuffState"]


def _fish_puff(e) -> int:
    """How far a pufferfish is blown up, as its client was shown it."""
    return e.data.get(PUFF, (None, 0))[1]


def _fish_tank(a: Client, x: int, z: int, size: int, deep: int) -> None:
    """Water of size x size x deep on the ground from (x, -60, z) on, in glass on every side and above."""
    run_command(a, f"fill {x - 1} -60 {z - 1} {x + size} {-60 + deep} {z + size} glass")
    run_command(a, f"fill {x} -60 {z} {x + size - 1} {-61 + deep} {z + size - 1} water")


@test()
def test_fish_flops_on_land_and_dies_there(srv):
    """AbstractFish.aiStep: "!isInWater() && onGround() && verticalCollision" - it jumps where it lies, 0.4 up, and is heard to. From the
    ground, where a tick leaves it 0.0784 downwards, that is 0.3216 up, and by the tick 0.5584, 0.712, 0.7842 - its highest -, then down
    again; it is on the ground eight ticks later and goes up in the next. It lands in its second tick, so it jumps in its third, its
    twelfth, its twenty-first ... And WaterAnimal.handleAirSupply: it has three hundred ticks of air and twenty more, then two of its
    three points are gone, and the last twenty ticks later. One that has no mind of its own (NoAI) lies still."""
    a = wet_start(srv)
    x, y, z = SPAWN
    _mob(a, "kCod", f'summon cod {x + 3} {y} {z} {{Tags:["f"]}}')
    _mob(a, "kCod", f'summon cod {x + 6} {y} {z} {{NoAI:1b,Tags:["still"]}}')
    COD = "@e[tag=f,limit=1]"
    flop, mark = mc.SOUND["kEntityCodFlop"], len(a.sounds)
    height, jumped = [], []
    for tick in range(1, 31):
        had = len([s for s in a.sounds[mark:] if s[0] == flop])
        step_game(a, 1)
        height.append(_lies(a, COD)[1] - y)
        if len([s for s in a.sounds[mark:] if s[0] == flop]) > had:
            jumped.append(tick)
    assert jumped == [3, 12, 21, 30], (jumped, height)
    assert [round(h, 3) for h in height[1:12]] == [0.0, 0.322, 0.558, 0.712, 0.784, 0.776, 0.691, 0.528, 0.29, 0.0, 0.322], height
    assert _lies(a, "@e[tag=still,limit=1]") == (x + 6, y, z)
    step_game(a, 285)
    assert _entity_tag(a, COD, "Health") == "3.0f", _entity_tag(a, COD, "Air")
    step_game(a, 10)
    assert _entity_tag(a, COD, "Health") == "1.0f", _entity_tag(a, COD, "Air")
    step_game(a, 40)
    assert _no_tag(a, COD, "Health")


@test()
def test_fish_make_a_school(srv):
    """FollowFlockLeaderGoal: a fish that follows nobody looks about once in two hundred ticks or a few more (reducedTickDelay(200 + nextInt(200) %
    20) looks, one every other tick) for one of its kind that leads; with none, whoever is within eight blocks follows it. So five
    cods in a tank are one school in the first look of any - four behind one, which leads and does not follow - and three behind
    another once the first is dead: their own looks were nearly due, but for the twenty ticks it is dying it is there to be found, and who
    chose it once more follows nobody and looks again two hundred ticks later. A salmon is no part of it. And who follows nobody swims about
    by itself (AbstractFish$FishSwimGoal)."""
    a = monster_start(srv)
    _fish_tank(a, 11, 5, 8, 3)
    cods = {}
    for i, (cx, cz) in enumerate(((12.5, 6.5), (16.5, 6.5), (14.5, 8.5), (12.5, 10.5), (16.5, 10.5))):
        cods[f"c{i}"] = _mob(a, "kCod", f'summon cod {cx} -58.5 {cz} {{Tags:["c{i}"]}}')
    salmon = _mob(a, "kSalmon", "summon salmon 14.5 -58.5 6.5")
    began = {tag: e.pos for tag, e in cods.items()}
    follows = lambda: {tag for tag, e in cods.items() if e.id in a.entities and "FollowFlockLeaderGoal" in _running(a, e)}      # noqa: E731
    step_game(a, 190)
    assert not follows(), follows()
    assert max(math.dist(e.pos, began[tag]) for tag, e in cods.items()) > 0.5, {tag: e.pos for tag, e in cods.items()}
    step_game(a, 45)
    school = follows()
    assert len(school) == 4 and "FollowFlockLeaderGoal" not in _running(a, salmon), (school, _running(a, salmon))
    (leader,) = set(cods) - school
    for e in cods.values():
        assert 10.9 < e.pos[0] < 19.1 and 4.9 < e.pos[2] < 13.1 and -60.1 < e.pos[1] < -56.9, e.pos      # (in the water, all of them)
    run_command(a, f"kill @e[tag={leader}]")
    step_game(a, 260)
    assert len(follows()) == 3 and leader not in follows(), (leader, follows())


@test()
def test_fish_flee_from_who_may_hurt_them(srv):
    """AvoidEntityGoal(Player.class, 8.0f, 1.6, 1.4, NO_SPECTATORS), of TargetingConditions.forCombat: a cod flees from a survivor it sees
    within eight blocks, and minds a creative player no more than nobody (Player.canBeSeenAsEnemy). It lies on the bottom of a basin, for
    it has no speed, seven blocks from her and in sight of her eyes over the rim: her line to it goes down six tenths of a block a
    block, and is 0.6 over the ground where that ends."""
    a = monster_start(srv)
    run_command(a, "fill 10 -63 5 17 -61 12 water")
    cod = _mob(a, "kCod", f"summon cod 15.5 -63 8.5 {{{NO_SPEED}}}")
    for _ in range(60):
        step_game(a, 1)
        assert "AvoidEntityGoal" not in _running(a, cod), _running(a, cod)
    change_mode(a, "gamemode survival")
    assert _until(a, lambda: "AvoidEntityGoal" in _running(a, cod), 100) is not None, _running(a, cod)


@test()
def test_fish_blows_itself_up(srv):
    """Pufferfish: PufferfishPuffGoal while anybody that lives is within two blocks who is no fish (#not_scary_for_pufferfish) - half at once,
    all of it forty ticks after ("inflateCounter > 40"), heard each time; and once nobody is, half of it out after sixty ticks and
    the rest forty behind that ("deflateTimer > 60", "> 100"). The goal is asked every other tick. It is as large as it says - 0.35 wide, 0.49, 0.7 -
    and is where that fits (Entity.refreshDimensions, fudgePositionAfterSizeChange): in the corner of a cell of glass it is pushed off the
    two walls as it grows, and stays there as it shrinks."""
    a = wet_start(srv)
    run_command(a, "fill 13 -60 7 15 -59 9 glass")
    run_command(a, "setblock 14 -60 8 water")
    fish = _mob(a, "kPufferfish", f"summon pufferfish 14.2 -60 8.2 {{{NO_SPEED}}}")
    _mob(a, "kCod", "summon cod 12.55 -60 8.5 {NoAI:1b}")       # (within two blocks of it wherever it is in its cell)
    up, out = mc.SOUND["kEntityPufferFishBlowUp"], mc.SOUND["kEntityPufferFishBlowOut"]

    def changes(ticks: int) -> list:
        """(tick, how far) of every change in so many ticks."""
        found, had = [], _fish_puff(fish)
        for tick in range(1, ticks + 1):
            step_game(a, 1)
            if _fish_puff(fish) != had:
                had = _fish_puff(fish)
                found.append((tick, had))
        return found

    assert changes(12) == [] and _fish_puff(fish) == 0
    mark = len(a.sounds)
    _mob(a, "kPig", "summon pig 12.55 -60 8.5 {NoAI:1b}")
    got = changes(60)
    assert [state for _, state in got] == [1, 2] and got[0][0] <= 4 and got[1][0] - got[0][0] == 40, got
    grown = _lies(a, "@e[type=pufferfish,limit=1]")
    assert 14.349 < grown[0] < 14.4 and 8.349 < grown[2] < 8.4, grown      # (it was at .2: half of 0.7 is the least there is room at)
    run_command(a, "kill @e[type=pig]")     # (it is dead at once, and so scares nobody)
    got = changes(110)
    assert [state for _, state in got] == [1, 0] and 61 <= got[0][0] <= 65 and got[1][0] - got[0][0] == 40, got
    assert _lies(a, "@e[type=pufferfish,limit=1]")[0::2] == grown[0::2], (_lies(a, "@e[type=pufferfish,limit=1]"), grown)
    heard = [s[0] for s in a.sounds[mark:] if s[0] in (up, out)]
    assert heard == [up, up, out, out], heard


@test()
def test_fish_stings_who_touches_it(srv):
    """Pufferfish.playerTouch and aiStep: blown up it hurts a survivor who touches it by one and how far it is blown up, poisons him for three
    seconds a step of that, and his client is told so (game event 9, which it hears - of a silent one it is not); and so a mob within 0.3
    of it, which is heard - but no fish. One whose tag says NoAI does both."""
    a, b = _lead_start(srv)
    run_command(a, "difficulty normal")
    run_command(a, "gamemode survival Bob")
    settle(a, b)
    bob, poison = b.entity_id, mc.EFFECT["kPoison"]
    x, y, z = SPAWN[0], SPAWN[1], SPAWN[2] - 2.0        # (where Bob is)

    def stung(more: str) -> tuple:
        """Bob beside a new one: what his client was told by the time his health is another, that health, and the poison he had first. (A
        player ticks in a game that stands, too: he touches it in his next tick, and is hurt again ten ticks after.)"""
        b.ignore = b.ignore - {"game_event"}
        hurt, sick = len(b.health_log), len(b.effect_log)
        a.send("chat_command", mc.mc_str(f"summon pufferfish {x + 1} {y} {z} {{NoAI:1b,{more}}}"))
        came = lambda _: len(b.health_log) > hurt and any(e[0] == "update" for e in b.effect_log[sick:])      # noqa: E731
        got = pass_ticks((b,), came)
        b.ignore = b.ignore | {"game_event"}
        events = [(r.u8(), r.f32()) for _, name, r in got if name == "game_event"]
        first = next(e for e in b.effect_log[sick:] if e[0] == "update")
        assert first[1:3] == (bob, poison), first
        health = b.health_log[hurt][0]
        # (One that is dying is touched, and stings, all the same: out of his reach first.)
        run_command(a, f"tp @e[type=pufferfish] {x + 20} {y} {z}")
        run_command(a, "kill @e[type=pufferfish]")
        run_command(a, "effect clear Bob")
        step_game(a, 24)
        settle(a, b)
        return events, health, first[3:5]

    events, health, had_poison = stung("PuffState:2")
    assert events[:1] == [(9, 0.0)] and set(events) == {(9, 0.0)} and health == 17.0 and had_poison == (0, 120), (events, health, had_poison)
    had = b.health
    events, health, had_poison = stung("Silent:1b,PuffState:1")
    assert events == [] and health == had - 2.0 and had_poison == (0, 60), (events, had, health, had_poison)
    # (One that is not blown up does nothing to him.)
    hurt = len(b.health_log)
    run_command(a, f"summon pufferfish {x + 1} {y} {z} {{NoAI:1b}}")
    step_game(a, 12)
    settle(a, b)
    assert all(h[0] == b.health for h in b.health_log[hurt:]), b.health_log[hurt:]
    run_command(a, "kill @e[type=pufferfish]")
    step_game(a, 24)

    mark = len(a.sounds)
    run_command(a, f"summon pig {x + 6} {y} {z} {{{NO_SPEED}}}")
    run_command(a, f"summon pufferfish {x + 6.9} {y} {z} {{NoAI:1b,PuffState:1}}")
    run_command(a, f"summon cod {x + 7.5} {y} {z} {{NoAI:1b}}")
    step_game(a, 1)
    PIG, COD = "@e[type=pig,limit=1]", "@e[type=cod,limit=1]"
    assert _entity_tag(a, PIG, "Health") == "8.0f" and _entity_tag(a, COD, "Health") == "3.0f", (_entity_tag(a, PIG, "Health"), _entity_tag(a, COD, "Health"))
    assert _entity_tag(a, PIG, "active_effects[0].id") == '"minecraft:poison"', _entity_tag(a, PIG, "active_effects")
    assert [s[0] for s in a.sounds[mark:]].count(mc.SOUND["kEntityPufferFishSting"]) == 1, a.sounds[mark:]


@test()
def test_fish_stays_where_it_was_let_out(srv):
    """AbstractFish.removeWhenFarAway: "!fromBucket() && !hasCustomName()" - seventy blocks from everybody a cod is gone at once
    (MobCategory.WATER_AMBIENT: sixty-four), but not one that was in a bucket or has a name."""
    a = wet_start(srv)
    x, y, z = SPAWN[0] + 70, SPAWN[1], SPAWN[2]
    for i, more in enumerate(("", "FromBucket:1b,", 'CustomName:"Fred",')):
        run_command(a, f'summon cod {x} {y} {z + 2 * i} {{{more}Tags:["s{i}"]}}')
    step_game(a, 3)
    there = [not _no_tag(a, f"@e[tag=s{i},limit=1]", "Health") for i in range(3)]
    assert there == [False, True, True], there


@test(heavy=True, level_type="minecraft:normal", level_seed=20261123, spawn_mobs="true")
def test_fish_spawn_in_the_ocean(srv):
    """NaturalSpawner of what is small and swims (WATER_AMBIENT), in the water over an ocean monument - which stands in a deep ocean, and each of
    those has a fish of its own -: they come within a few ticks, in the thirteen blocks below the sea's surface (checkSurfaceWaterAnimalSpawnRules)
    and in the water; and a group is a school as it is made (AbstractSchoolingFish.finalizeSpawn): somebody follows long before the
    two hundred ticks are over after which any looks about for a school by itself."""
    kinds = ("kCod", "kSalmon", "kTropicalFish", "kPufferfish")
    srv.console("tick freeze")
    srv.wait_log("The game is frozen")
    a = srv.client()
    join(a, "Alice", view=6)
    a.send("player_loaded")
    collect(a, ticks=4)     # (terrain that has just been made: its water is told of)
    make_op(srv, a, "Alice")
    run_command(a, "kill @e[type=!player]")
    a.send("debug_subscription_request", mc.debug_subscription_request("kGoalSelectors"))
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str("locate structure minecraft:monument"))
    until(a, lambda _: len(a.chat) > mark, ticks=6000)
    (said,) = a.said(mark)
    a.mark_chat_read()
    assert said["translate"] == "commands.locate.structure.success", said
    mx, _, mz = (int(v) if v != "~" else v for v in said["with"][1]["with"][0]["with"])
    taken_to(srv, a, "Alice", mx, 100, mz, 6)
    fish = lambda: [e for kind in kinds for e in of_type(a, kind).values()]      # noqa: E731
    follow = lambda: any("FollowFlockLeaderGoal" in _running(a, e) for e in fish())      # noqa: E731
    seen = _until_by(a, lambda: bool(fish()), 200, 5)
    assert seen, (mx, mz)
    for e in fish():
        assert 48.0 < e.spawned[0][1] < 64.0, (e.spawned, mx, mz)
    assert _until_by(a, follow, 100, 5), [(e.pos, _running(a, e)) for e in fish()]
