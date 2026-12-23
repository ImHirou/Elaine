# SPDX-License-Identifier: GPL-3.0-or-later
# The rabbit (src/server/mobs/mob_rabbit.cpp).

RABBIT_DATA = mc._constants("entities.hpp", "rabbit")
RABBIT_EVIL = 99
RABBIT_HOSTILE, RABBIT_NEUTRAL = 5, 6       # SoundSource


def _rabbit_kind(e) -> int:
    told = e.data.get(RABBIT_DATA["kType"], (mc.SERIALIZER["kInt"], 0))
    assert told[0] == mc.SERIALIZER["kInt"], told
    return told[1]


def _rabbit_hops(a: Client, one, done, ticks: int) -> tuple:
    """The ticks in which it left the ground, until `done` - entity event 1 -, and those in which it was heard to."""
    hops, heard = [], []
    for tick in range(1, ticks + 1):
        mark, sounds = len(a.entity_log), len(a.sounds)
        step_game(a, 1)
        hops += [tick for what in a.entity_log[mark:] if what == ("entity_event", one.id, 1)]
        heard += [tick for s in a.sounds[sounds:] if s[0] == mc.SOUND["kEntityRabbitJump"]]
        if done():
            return hops, heard
    raise AssertionError(f"never: it is at {one.pos}, and hopped in {hops}")


@test()
def rabbit_goes_in_hops(srv: Server):
    """A rabbit goes nowhere but in hops (Rabbit.customServerAiStep): after a carrot it leaves the ground once in some twenty ticks -
    ten of them it has stood since it came down -, and whoever sees it is told of each hop (event 1), and hears it. One that runs from a
    player who is not creative stands for three, and so it does from a monster. (RabbitAvoidEntityGoal, setLandingDelay.)"""
    a = monster_start(srv)
    x, y, z = SPAWN
    give(a, 36, I["kCarrot"])
    hold(a, 0)
    one = _mob(a, "kRabbit", f"summon rabbit {x + 8} {y} {z} {{PersistenceRequired:1b}}")
    hops, heard = _rabbit_hops(a, one, lambda: math.dist(one.pos, SPAWN) < 3.5, 600)
    assert len(hops) >= 3 and hops == heard, (hops, heard)
    gaps = [later - sooner for sooner, later in zip(hops, hops[1:])]
    # (In the air for nine ticks or eleven, by whether its jump pushes it up as well - six at the speed it strolls at -, and ten on the ground.)
    assert min(gaps) >= 16, gaps

    def runs(line: str | None) -> None:
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        one = _mob(a, "kRabbit", f"summon rabbit {x + 3} {y} {z} {{PersistenceRequired:1b}}")
        if line:
            run_command(a, line)
        ran = set()

        def away() -> bool:
            ran.update(_running(a, one))
            return math.hypot(one.pos[0] - x, one.pos[2] - z) > 8
        hops, _ = _rabbit_hops(a, one, away, 600)
        gaps = [later - sooner for sooner, later in zip(hops, hops[1:])]
        assert "RabbitAvoidEntityGoal" in ran and min(gaps) < 16, (ran, hops)     # (...and three)

    run_command(a, "clear @s")
    runs(f"summon zombie {x + 1} {y} {z} {{NoAI:1b,PersistenceRequired:1b}}")
    change_mode(a, "gamemode survival")
    runs(None)


@test()
def rabbit_has_the_coat_of_its_biome_or_of_its_parents(srv: Server):
    """What a rabbit is one of (Rabbit.getRandomRabbitVariant): on a plain brown, salt or black, never another; a young one what its
    parents are but for one time in twenty. A tag's `RabbitType` is any number: one that is none is brown. An egg says it too
    (rabbit/variant); its egg on a rabbit makes a young one."""
    a = monster_start(srv)
    x, y, z = SPAWN
    # (One of the three alone in sixty: less than one run in 10^13.)
    kinds = [_rabbit_kind(_mob(a, "kRabbit", f"summon rabbit {x + 2 + i % 8} {y} {z - 4 + i // 8}")) for i in range(60)]
    assert set(kinds) <= {0, 2, 5} and len(set(kinds)) > 1, kinds
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    for said, want in (("4", 4), ("99", RABBIT_EVIL), ("6", 0), ("-1", 0), ("2147483647", 0), ("3.9d", 3), ('"4"', 0)):
        assert _rabbit_kind(_mob(a, "kRabbit", f"summon rabbit {x + 3} {y} {z} {{NoAI:1b,RabbitType:{said}}}")) == want, said
    _mob(a, "kRabbit", f'summon rabbit {x + 3} {y} {z} {{Tags:["least"],{NO_SPEED},MoreCarrotTicks:-2147483648}}')
    step_game(a, 2)
    assert _entity_tag(a, "@e[tag=least,limit=1]", "MoreCarrotTicks") == "-2147483648"
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)

    # ---- two of gold: theirs is of gold, or the plain's
    for side in (0.0, 1.0):
        _mob(a, "kRabbit", f"summon rabbit {x + 3} {y} {z + side} {{RabbitType:4,InLove:600}}")
    assert _until(a, lambda: len(of_type(a, "kRabbit")) == 3, 400) is not None
    settle(a)
    (young,) = [e for e in of_type(a, "kRabbit").values() if e.data.get(mc.AGEABLE_DATA["kBaby"], (0, False))[1]]
    assert _rabbit_kind(young) in (4, 0, 2, 5), young.data
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)

    # ---- eggs
    run_command(a, "clear @s")
    run_command(a, 'give @s rabbit_spawn_egg[rabbit/variant="white_splotched"]')
    hold(a, 0)
    click(a, (math.floor(x) + 2, math.floor(y) - 1, math.floor(z)), 1, seq=9000)
    collect(a)
    (grown,) = of_type(a, "kRabbit").values()
    assert _rabbit_kind(grown) == 3
    _use_on(a, grown, None)
    (young,) = [e for e in of_type(a, "kRabbit").values() if e.id != grown.id]
    assert _rabbit_kind(young) == 3 and young.data[mc.AGEABLE_DATA["kBaby"]] == (mc.SERIALIZER["kBoolean"], True)


@test()
def rabbit_that_is_a_killer(srv: Server):
    """The killer rabbit (Rabbit.setVariant of EVIL): it is called so, is armored by eight and hits for eight, and goes for a player and
    a wolf; it is heard among what is hostile. Any other rabbit has none of it, and hits nobody - and the killer runs from nobody."""
    a = monster_start(srv)
    x, y, z = SPAWN
    mild = _mob(a, "kRabbit", f"summon rabbit {x + 3} {y} {z + 9} {{NoAI:1b}}")
    evil = _mob(a, "kRabbit", f"summon rabbit {x + 3} {y} {z} {{RabbitType:99,PersistenceRequired:1b}}")
    named = _mob(a, "kRabbit", f'summon rabbit {x + 3} {y} {z + 9} {{NoAI:1b,RabbitType:99,CustomName:"Toast"}}')
    NAME, TEXT = mc.DATA["kCustomName"], mc.SERIALIZER["kOptionalComponent"]
    assert evil.data[NAME] == (TEXT, {"translate": "entity.minecraft.killer_bunny"}) and _rabbit_kind(evil) == RABBIT_EVIL, evil.data
    assert named.data[NAME] == (TEXT, "Toast") and NAME not in mild.data
    three = [mild, evil, named]
    assert _attribute(a, three, "armor get") == [0.0, 8.0, 8.0] and _attribute(a, three, "attack_damage get") == [3.0, 8.0, 8.0]
    run_command(a, f"kill {_dashed(named)}")
    run_command(a, f"kill {_dashed(mild)}")

    # ---- after her, once she may be hurt
    step_game(a, 60)
    assert a.health == 20.0
    change_mode(a, "gamemode survival")
    sounds, ran = len(a.sounds), set()

    def bitten() -> bool:
        ran.update(_running(a, evil))
        return a.health < 20.0
    assert _until(a, bitten, 600) is not None, (evil.pos, ran)
    assert a.health == 12.0 and "MeleeAttackGoal" in ran and "RabbitAvoidEntityGoal" not in ran, (a.health, ran)
    heard = {(s[0], s[1]) for s in a.sounds[sounds:]}
    assert {(mc.SOUND["kEntityRabbitAttack"], RABBIT_HOSTILE), (mc.SOUND["kEntityRabbitJump"], RABBIT_HOSTILE)} <= heard, heard
    change_mode(a, "gamemode creative")

    # ---- a wolf that stands
    wolf = _mob(a, "kWolf", f"summon wolf {x - 4} {y} {z} {{NoAI:1b,PersistenceRequired:1b,Tags:[prey]}}")
    assert _until(a, lambda: any(hit[0] == wolf.id and hit[2] == evil.id for hit in a.damage_events), 600) is not None, evil.pos


@test()
def rabbit_eats_what_is_ripe_of_a_garden(srv: Server):
    """A rabbit that stands at carrots that are ripe bites them: they are one age younger, in the crumbs of what they were, and it wants
    no more for a while (Rabbit.RaidGardenGoal: MoreCarrotTicks). What is not ripe it leaves alone, as does one that has had enough -
    and all of it by the rule mob_griefing."""
    a = monster_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    CARROTS = B["kCarrots"]
    run_command(a, "gamerule minecraft:random_tick_speed 0")       # (nothing grows or dries meanwhile)
    # (Farther from each other than any of them looks: sixteen.)
    full, eaten, green = (x + 3, y, z), (x + 3, y, z + 20), (x + 3, y, z - 20)
    for (cx, cy, cz), age in ((full, 7), (eaten, 7), (green, 6)):
        setblock(a, (cx, cy - 1, cz), "farmland[moisture=7]")
        setblock(a, (cx, cy, cz), f"carrots[age={age}]")
    for (cx, cy, cz), tag in ((full, '["full"],MoreCarrotTicks:100000'), (eaten, '["eats"]'), (green, '["green"]')):
        _mob(a, "kRabbit", f"summon rabbit {cx + 0.5} {cy - 0.0625} {cz + 0.5} {{{NO_SPEED},RabbitType:1,Tags:{tag}}}")
    # (Not while mobs may not change the world: the rule is asked with every look.)
    run_command(a, "gamerule minecraft:mob_griefing false")
    assert not step_game(a, 10)
    run_command(a, "gamerule minecraft:mob_griefing true")
    mark = len(a.level_events)
    got = step_game(a, 3)
    assert got.get(eaten) == CARROTS + 6 and full not in got and green not in got, got
    assert [e[:3] for e in a.level_events[mark:] if e[0] == 2001] == [(2001, eaten, CARROTS + 7)], a.level_events[mark:]
    # "moreCarrotTicks -= nextInt(3)", of forty
    wants = lambda: int(_entity_tag(a, "@e[tag=eats,limit=1]", "MoreCarrotTicks"))      # noqa: E731
    assert 34 <= wants() <= 40, wants()
    # It wants more after some forty ticks, and looks again in a hundred to two hundred looks: there is nothing ripe.
    got = {}
    for _ in range(9):
        got.update(step_game(a, 50))
    assert not got and wants() == 0, (got, wants())
