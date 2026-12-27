# SPDX-License-Identifier: GPL-3.0-or-later
# The bee (src/server/mobs/mob_bee.cpp) and what its hive makes of it (src/server/blocks/hives.cpp).

BEE_DATA = mc._constants("entities.hpp", "bee")
BEE_ROLLS, BEE_STUNG, BEE_NECTAR = 2, 4, 8
# One that goes nowhere, on the ground or off it, and does not fall.
BEE_STILL = 'NoGravity:1b,attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:flying_speed",base:0d}]'
BEE_LEVEL_EVENT = 2011      # LevelEvent.PARTICLES_BEE_GROWTH


def _bee_flags(e) -> int:
    return e.data.get(BEE_DATA["kFlags"], (0, 0))[1]


def _bee_anger_end(e) -> int:
    return e.data.get(BEE_DATA["kAngerEndTime"], (0, -1))[1]


def _bee_start(srv: Server, time: int = 1000) -> tuple:
    """An operator in a game that stands still, on normal, by day, where nothing grows or shuts by itself (random ticks); and the
    block she stands in."""
    a = wet_start(srv)
    run_command(a, "difficulty normal")
    run_command(a, "gamerule minecraft:random_tick_speed 0")
    run_command(a, f"time set {time}")
    return a, tuple(math.floor(v) for v in SPAWN)


def _bee_inside(more: str = "", been: int = 0, least: int = 5) -> str:
    """An occupant of a hive: one that does not think - once it is out it stays where it came out."""
    return '{entity_data:{id:"minecraft:bee",NoAI:1b%s},ticks_in_hive:%d,min_ticks_in_hive:%d}' % (more, been, least)


def _bee_tag(a: Client, e, path: str) -> str | None:
    """What an operator is told of its tag; None where it has no such key."""
    said = run_command(a, f"data get entity {_dashed(e)} {path}")["said"]
    return shown(said[0]["with"][-1]) if said[0].get("translate") == "commands.data.entity.query" else None


def _bee_told(a: Client, e) -> dict:
    """What an operator who asked for `bees` was last told of it (DebugBeeInfo)."""
    r = mc.Reader(a.debug_values[(e.id, mc.DEBUG_SUBSCRIPTION["kBees"])])
    at = lambda: mc.unpack_block_pos(r.u64()) if r.bool() else None
    out = {"hive": at(), "flower": at(), "ticks": r.varint(), "given_up": [mc.unpack_block_pos(r.u64()) for _ in range(r.varint())]}
    r.done()
    return out


def _bee_asks(a: Client, *what: str) -> None:
    a.send("debug_subscription_request", mc.debug_subscription_request(*what))
    settle(a)


def _bee_heard(a: Client, sound: str, since: int = 0) -> list:
    """Where a sound was heard."""
    return [s[2] for s in a.sounds[since:] if s[0] == mc.SOUND_IDS[sound]]


@test()
def bee_takes_nectar_home(srv: Server):
    """A bee over a meadow finds a flower, hovers over it for twenty seconds and has nectar then - heard at it -, goes to its hive and
    in: heard at the hive's corner, it is gone, and the hive has it as it was, for two minutes at the least, and knows its flower
    (BeePollinateGoal, BeeGoToHiveGoal, BeeEnterHiveGoal, BeehiveBlockEntity.addOccupant). An operator who asks is told of its hive
    and its flower (DebugBeeInfo). (The hive is far from the meadow: from a flower beside it a bee is home in the tick it has its
    nectar, and nobody ever sees it with it.)"""
    a, (x, y, z) = _bee_start(srv)
    _bee_asks(a, "kBees")
    run_command(a, f"fill {x + 2} {y} {z - 6} {x + 12} {y} {z + 6} poppy")
    hive = (x + 26, y + 1, z)
    setblock(a, (hive[0], y, z), "stone")
    setblock(a, hive, "beehive[facing=west]")
    e = _mob(a, "kBee", f"summon bee {x + 7.5} {y + 1.5} {z + 0.5} {{hive_pos:[I;{hive[0]},{hive[1]},{hive[2]}]}}")
    step_game(a, 2)
    assert _bee_told(a, e) == {"hive": hive, "flower": None, "ticks": 0, "given_up": []}
    for _ in range(200):
        step_game(a, 10)
        if _bee_flags(e) & BEE_NECTAR:
            break
    assert _bee_flags(e) == BEE_NECTAR, "it never had its nectar"
    assert _bee_heard(a, "entity.bee.pollinate")
    told = _bee_told(a, e)
    flower = told["flower"]
    assert told["hive"] == hive and flower[1] == y and x + 2 <= flower[0] <= x + 12 and z - 6 <= flower[2] <= z + 6, told
    assert _bee_tag(a, e, "flower_pos") == "[I; %d, %d, %d]" % flower
    run_command(a, f"tp Alice {x + 20.5} {y} {z + 6.5}")        # (a sound is heard sixteen blocks away)
    for _ in range(60):
        step_game(a, 20)
        if e.id not in a.entities:
            break
    assert e.id not in a.entities, "it never came home"
    assert _bee_heard(a, "block.beehive.enter") == [tuple(map(float, hive))]
    inside = block_data(srv, hive)
    assert "HasNectar: 1b" in inside and "min_ticks_in_hive: 2400" in inside and "flower_pos: [I; %d, %d, %d]" % flower in inside, inside
    assert "hive_pos" not in inside and "Pos:" not in inside, inside       # (IGNORED_BEE_TAGS)


@test()
def bee_comes_out_by_day_and_dry(srv: Server):
    """BeehiveBlockEntity.releaseOccupant: one whose time is up stays in at night, while it rains, and behind a block at the hive's
    front - and comes out else, half a block and half its width before the front, as old as it is by now, with nothing that pulls
    it down. It brings the honey of its nectar and has none then, and knows the hive and, mostly, the flower the hive knows."""
    a, (x, y, z) = _bee_start(srv, 13000)
    at, HIVE = (x + 5, y, z), mc.BLOCK["kBeehive"]
    front = (at[0], at[1], at[2] - 1)

    def comes_out(why: str) -> None:
        step_game(a, 2)
        assert len(of_type(a, "kBee")) == 1, why
        run_command(a, "kill @e[type=bee]")
        step_game(a, 21)

    setblock(a, at, f"beehive[facing=north]{{bees:[{_bee_inside()}]}}")
    step_game(a, 20)
    assert not of_type(a, "kBee"), "it is night"
    assert re.search(r"ticks_in_hive: 2\d", block_data(srv, at)), block_data(srv, at)
    run_command(a, "time set 1000")
    comes_out("it is day")
    assert block_data(srv, at, "bees") == "[]"

    run_command(a, "weather rain")
    step_game(a, 3)
    setblock(a, at, "air")
    setblock(a, at, f"beehive[facing=north]{{bees:[{_bee_inside()}]}}")
    step_game(a, 20)
    assert not of_type(a, "kBee"), "it rains"
    run_command(a, "weather clear")
    step_game(a, 30)
    assert len(of_type(a, "kBee")) == 1, "it rains no more"
    run_command(a, "kill @e[type=bee]")
    step_game(a, 21)

    setblock(a, front, "stone")
    setblock(a, at, "air")
    setblock(a, at, f"beehive[facing=north]{{bees:[{_bee_inside()}]}}")
    step_game(a, 20)
    assert not of_type(a, "kBee"), "its way is blocked"
    setblock(a, front, "air")
    comes_out("its way is free")

    # A young one, with nectar, a hundred ticks in; the hive knows a flower.
    setblock(a, at, "air")
    young = _bee_inside(",Age:-1000,HasNectar:1b,CropsGrownSincePollination:4,TicksSincePollination:9", been=100)
    setblock(a, at, f"beehive[facing=north]{{bees:[{young}]}}")
    mark = len(a.sounds)
    got = step_game(a, 1)
    (e,) = of_type(a, "kBee").values()
    # (Half of what a grown one is, 0.55 wide and 0.5 high.)
    want = (at[0] + 0.5, at[1] + 0.5 - 0.125, at[2] + 0.5 - 0.55 - 0.1375)
    assert math.dist(e.spawned[0], want) < 1e-6, (e.spawned, want)
    assert _bee_flags(e) == 0 and e.data[mc.DATA["kNoGravity"]][1], e.data
    assert got.get(at) in (HIVE + 1, HIVE + 2), got         # (two of honey, one time in a hundred)
    assert _bee_heard(a, "block.beehive.exit", mark) == [(at[0] + 0.5, at[1] + 0.5, at[2] + 0.5)]
    assert -899 <= int(_bee_tag(a, e, "Age")) <= -890, _bee_tag(a, e, "Age")
    assert _bee_tag(a, e, "hive_pos") == "[I; %d, %d, %d]" % at and _bee_tag(a, e, "CropsGrownSincePollination") == "0"
    assert _bee_tag(a, e, "flower_pos") is None
    run_command(a, "kill @e[type=bee]")
    step_game(a, 21)

    # Three, and a flower: each knows it nine times in ten - one time in a thousand none does.
    setblock(a, at, "air")
    setblock(a, at, f"beehive[facing=north]{{flower_pos:[I;1,-60,2],bees:[{','.join([_bee_inside()] * 3)}]}}")
    step_game(a, 8)
    bees = list(of_type(a, "kBee").values())
    assert len(bees) == 3, bees
    assert "[I; 1, -60, 2]" in [_bee_tag(a, e, "flower_pos") for e in bees]


@test()
def bee_stings_once(srv: Server):
    """A bee that a survivor has hurt is angry at her, and so is another beside it, once the first can see her (BeeHurtByOtherGoal).
    They are out of reach; as she comes near they roll, and each stings her: two points of its own damage type, a sting that stays in
    her, and ten seconds of poison on normal. Then it has stung, is angry no more, and goes for nobody."""
    a, (x, y, z) = _bee_start(srv)
    change_mode(a, "gamemode survival")     # (ahead of Bob, who would be told of it)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    STINGERS, STING = mc.DATA["kStingerCount"], mc.DAMAGE_TYPE["minecraft:sting"]
    calm = _mob(a, "kBee", f"summon bee {x + 6.5} {y + 0.6} {z - 0.6} {{{BEE_STILL}}}")
    step_game(a, 22)
    assert _bee_anger_end(calm) == -1 and _bee_tag(a, calm, "angry_at") is None
    hits = len(a.damage_events)
    hurt = _mob(a, "kBee", f'summon bee {x + 7.6} {y + 0.6} {z + 0.5} {{{BEE_STILL},{_hurt_by("Alice")}}}')
    step_game(a, 4)
    assert _bee_anger_end(hurt) > 0 and _bee_anger_end(calm) > 0, (hurt.data, calm.data)
    assert _bee_flags(hurt) == _bee_flags(calm) == 0, "she is not near"
    assert _bee_tag(a, hurt, "anger_end_time") == f"{_bee_anger_end(hurt)}L"
    # A block from both. (Each asks for a way to her once a second at the most, which it did just now. The second to sting finds
    # her hurt already, and has to try again. What the first gave her is taken from her: behind a tick of poison a sting is no
    # blow of its own.)
    run_command(a, f"tp Alice {x + 6.5} {y} {z + 0.5}")
    for _ in range(45):
        step_game(a, 1)
        if any(_bee_flags(e) & BEE_STUNG for e in (hurt, calm)):
            break
    assert sorted(_bee_flags(e) for e in (hurt, calm)) == [BEE_ROLLS, BEE_STUNG], (hurt.data, calm.data)
    assert '"minecraft:poison"' in _entity_tag(a, "Alice", "active_effects")
    run_command(a, "effect clear Alice")
    for _ in range(12):
        step_game(a, 5)
        if all(_bee_flags(e) & BEE_STUNG for e in (hurt, calm)):
            break
    settle(a, b)
    assert _bee_flags(hurt) == _bee_flags(calm) == BEE_STUNG, (hurt.data, calm.data)
    assert _bee_anger_end(hurt) == _bee_anger_end(calm) == -1
    stung = [h for h in a.damage_events[hits:] if h[1] == STING]
    assert {h[2] for h in stung} == {hurt.id, calm.id} and len(stung) == 2 and {h[0] for h in stung} == {a.entity_id}, stung
    assert b.entities[a.entity_id].data[STINGERS] == (mc.SERIALIZER["kInt"], 2) == a.own_data[STINGERS], a.own_data
    assert len(_bee_heard(a, "entity.bee.sting")) == 2
    assert '"minecraft:poison"' in _entity_tag(a, "Alice", "active_effects")
    assert _bee_tag(a, hurt, "angry_at") is None
    hits = len(a.damage_events)
    step_game(a, 45)
    assert not [h for h in a.damage_events[hits:] if h[1] == STING], "it has one sting"


@test(slow=True)
def bee_dies_of_its_sting(srv: Server):
    """Bee.customServerAiStep: one that has stung is dead within twelve hundred ticks - every fifth of them by a draw that is likelier
    the longer it is ago, and is of one in the end -, and one that has not lives on. Under water for more than a second it is
    hurt."""
    a, (x, y, z) = _bee_start(srv)
    stung = _mob(a, "kBee", f"summon bee {x + 2.5} {y + 1} {z + 0.5} {{{BEE_STILL},HasStung:1b}}")
    well = _mob(a, "kBee", f"summon bee {x + 4.5} {y + 1} {z + 0.5} {{{BEE_STILL}}}")
    assert _bee_flags(stung) == BEE_STUNG and _bee_flags(well) == 0
    run_command(a, f"fill {x + 6} {y} {z - 1} {x + 8} {y + 3} {z + 1} glass")
    run_command(a, f"fill {x + 7} {y} {z} {x + 7} {y + 2} {z} water")
    wet = _mob(a, "kBee", f"summon bee {x + 7.5} {y + 0.5} {z + 0.5} {{{BEE_STILL}}}")
    DROWN = mc.DAMAGE_TYPE["minecraft:drown"]
    step_game(a, 20)
    assert not [h for h in a.damage_events if h[:2] == (wet.id, DROWN)]
    step_game(a, 4)
    assert [h for h in a.damage_events if h[:2] == (wet.id, DROWN)]
    for _ in range(13):
        step_game(a, 100)
        if stung.id not in a.entities:
            break
    assert stung.id not in a.entities and well.id in a.entities


@test()
def bee_that_is_hit_leaves_its_flower(srv: Server):
    """Bee.hurtServer: "beePollinateGoal.stopPollinating()" - and its navigation, which stood still for as long as it hovered
    (Bee$1.tick), goes on: it is off to somewhere else. It looks for no flower for ten seconds then."""
    a, (x, y, z) = _bee_start(srv)
    _bee_asks(a, "kGoalSelectors")
    flower = (x + 4, y, z)
    setblock(a, flower, "poppy")
    # (It stays over its flower until it has seen it. From further off it may never get there: what gains less than three thousandths
    # of a block a tick along an axis stands still along it, LivingEntity.aiStep, and a bee that hovers gains four in all.)
    e = _mob(a, "kBee", f"summon bee {x + 4.5} {y + 1.5} {z + 0.5} {{{BEE_STILL}}}")
    away = lambda: math.dist(e.pos, (flower[0] + 0.5, y + 0.6, z + 0.5))
    for _ in range(20):
        step_game(a, 5)
        if "BeePollinateGoal" in _running(a, e):
            break
    for speed, value in (("movement_speed", 0.3), ("flying_speed", 0.6)):
        run_command(a, f"attribute {_dashed(e)} minecraft:{speed} base set {value}")
    step_game(a, 20)
    assert "BeePollinateGoal" in _running(a, e) and away() < 1.0, (_running(a, e), e.pos)
    run_command(a, f"damage {_dashed(e)} 1")
    step_game(a, 3)
    assert "BeePollinateGoal" not in _running(a, e), _running(a, e)
    for _ in range(36):
        step_game(a, 5)
        assert "BeePollinateGoal" not in _running(a, e)
        if away() > 2.5:
            break
    assert away() > 2.5, "it hangs where it was"


@test()
def bee_goes_back_to_the_flower_it_knows(srv: Server):
    """BeeGoToKnownFlowerGoal: one that has had no nectar for thirty seconds goes to the flower it knows, further off than it looks
    for one. ValidateFlowerGoal: what is no flower is forgotten within two seconds - but not where the world does not reach, which
    is not loaded (Level.isLoaded: "if (isInValidBounds(pos))")."""
    a, (x, y, z) = _bee_start(srv)
    _bee_asks(a, "kGoalSelectors")
    flower = (x + 18, y, z)
    setblock(a, flower, "poppy")
    e = _mob(a, "kBee", f"summon bee {x + 3.5} {y + 1.5} {z + 0.5} {{TicksSincePollination:700,flower_pos:[I;{x + 18},{y},{z}]}}")
    step_game(a, 4)
    assert "BeeGoToKnownFlowerGoal" in _running(a, e), _running(a, e)
    for _ in range(100):
        step_game(a, 10)
        if "BeePollinateGoal" in _running(a, e):
            break
    assert "BeePollinateGoal" in _running(a, e), (e.pos, "it did not get there")
    assert _bee_tag(a, e, "flower_pos") == "[I; %d, %d, %d]" % flower
    run_command(a, "kill @e[type=bee]")

    grass = _mob(a, "kBee", f"summon bee {x + 2.5} {y + 1} {z + 4.5} {{{BEE_STILL},flower_pos:[I;{x},{y - 1},{z}]}}")
    under = _mob(a, "kBee", f"summon bee {x + 4.5} {y + 1} {z + 4.5} {{{BEE_STILL},flower_pos:[I;{x},-70,{z}]}}")
    step_game(a, 60)
    assert _bee_tag(a, grass, "flower_pos") is None
    assert _bee_tag(a, under, "flower_pos") == f"[I; {x}, -70, {z}]"


@test()
def bee_gives_up_on_a_hive_it_can_not_get_to(srv: Server):
    """BeeGoToHiveGoal: behind glass, a bee with nectar gives up on its hive with the first look for a way (dropAndBlacklistHive), and
    ten seconds later takes the other that is there (BeeLocateHiveGoal). Once it has given up on both it forgets that, and begins
    with the nearest again."""
    a, (x, y, z) = _bee_start(srv)
    _bee_asks(a, "kBees")
    near, far = (x + 10, y + 1, z), (x + 13, y + 1, z)
    for at in (near, far):
        setblock(a, at, "beehive")
    run_command(a, f"fill {x + 2} {y} {z - 2} {x + 6} {y + 4} {z + 2} glass hollow")
    e = _mob(a, "kBee", f"summon bee {x + 4.5} {y + 1.5} {z + 0.5} {{HasNectar:1b,hive_pos:[I;{near[0]},{near[1]},{near[2]}]}}")
    # (Two hundred ticks to the next, and the way it is on by then has to be over: it flies about in there.)
    for given_up in ([near], [near, far], [near]):
        for _ in range(80):
            step_game(a, 5)
            if _bee_told(a, e)["given_up"] == given_up:
                break
        told = _bee_told(a, e)
        assert (told["hive"], told["given_up"]) == (None, given_up), told


@test(slow=True)
def bee_looks_past_what_it_can_not_reach(srv: Server):
    """findNearbyFlower: a bee in a shaft of glass, with more than three hundred leaves of a cherry tree about it that it cannot get to
    and one that it can, further than all of those: it finds that one. (Vanilla with its first look, which tries them all; this
    server sixteen at a time, one to three seconds apart, and none twice before it has come through - the first would be tried
    again before the last, for ever: thirty seconds are fifteen looks.)"""
    a, (x, y, z) = _bee_start(srv)
    bx, by, bz = x + 8, y + 8, z
    for low, high in ((-5, -2), (2, 3)):
        run_command(a, f"fill {bx - 5} {by + low} {bz - 5} {bx + 5} {by + high} {bz + 5} cherry_leaves[persistent=true]")
    run_command(a, f"fill {bx - 1} {by - 1} {bz - 1} {bx + 6} {by + 1} {bz + 1} glass")
    run_command(a, f"fill {bx + 4} {by + 1} {bz - 1} {bx + 6} {by + 5} {bz + 1} glass")
    run_command(a, f"fill {bx} {by} {bz} {bx + 5} {by} {bz} air")
    run_command(a, f"fill {bx + 5} {by} {bz} {bx + 5} {by + 3} {bz} air")
    leaf = (bx + 5, by + 4, bz)
    setblock(a, leaf, "cherry_leaves[persistent=true]")
    nearer = sum(abs(dx) + abs(dy) + abs(dz) < 9 and not (dx >= 4 and abs(dz) <= 1 and dy > 0)
                 for dx in range(-5, 6) for dy in (-5, -4, -3, -2, 2, 3) for dz in range(-5, 6))
    assert nearer > 300, nearer
    e = _mob(a, "kBee", f"summon bee {bx + 0.5} {by + 0.2} {bz + 0.5} {{{BEE_STILL}}}")
    for _ in range(40):
        step_game(a, 50)
        if _bee_tag(a, e, "flower_pos") is not None:
            break
    assert _bee_tag(a, e, "flower_pos") == "[I; %d, %d, %d]" % leaf


@test(slow=True)
def bee_leaves_its_sting_for_a_while(srv: Server):
    """LivingEntity.removeStingerTime: the sting in a cow falls out after 580 ticks (20 * (30 - 1)). One in a player goes where she
    goes: she is the same ServerPlayer in another dimension, and who sees her come sees it."""
    a, (x, y, z) = _bee_start(srv)
    run_command(a, "difficulty easy")       # (no poison)
    STINGERS, INT = mc.DATA["kStingerCount"], mc.SERIALIZER["kInt"]
    cow = _mob(a, "kCow", f"summon cow {x + 4.5} {y} {z + 0.5} {{NoAI:1b}}")
    e = _mob(a, "kBee", f"summon bee {x + 3.5} {y + 0.5} {z + 0.5} {{{BEE_STILL},{_hurt_by(cow)}}}")
    for _ in range(40):
        step_game(a, 1)
        if _bee_flags(e) & BEE_STUNG:
            break
    assert cow.data.get(STINGERS) == (INT, 1), cow.data
    step_game(a, 570)
    assert cow.data[STINGERS] == (INT, 1), "too early"
    step_game(a, 15)
    assert cow.data[STINGERS] == (INT, 0), "it sticks"
    run_command(a, "kill @e[type=!player]")

    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    ida = a.entity_id
    b.order = []
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 10.5 70 8.5"))
    crossed(b, said=False)
    b.send("player_loaded")
    settle(a, b)
    change_mode(a, "gamemode survival")
    e = _mob(a, "kBee", f"summon bee {x + 1.5} {y + 0.5} {z + 0.5} {{{BEE_STILL},{_hurt_by('Alice')}}}")
    for _ in range(40):
        step_game(a, 1)
        if _bee_flags(e) & BEE_STUNG:
            break
    assert a.own_data.get(STINGERS) == (INT, 1), a.own_data
    cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 70 8.5")
    a.send("player_loaded")
    pass_ticks((a, b), lambda _: ida in b.entities)
    assert b.entities[ida].data.get(STINGERS) == (INT, 1), b.entities[ida].data


@test()
def bee_is_angry_at_what_blows_at_its_hive(srv: Server):
    """BeehiveBlock.onExplosionHit: a hive that TNT blows up has the bees about it after a player who is near, whoever lit it. A burst
    of a breeze's wind does nothing to a gate while mobs may do nothing to the world (mob_griefing; Explosion.canTriggerBlocks) - but
    a hive does not ask that."""
    a, (x, y, z) = _bee_start(srv)
    change_mode(a, "gamemode survival")
    alice = "[I; %d, %d, %d, %d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid("Alice")))

    # (Eight blocks from her: as far as its blast reaches.)
    hive = (x + 7, y, z)
    setblock(a, hive, "beehive[facing=west]")
    e = _mob(a, "kBee", f"summon bee {x + 12.5} {y + 1} {z + 0.5} {{{BEE_STILL},Invulnerable:1b}}")
    step_game(a, 5)
    assert _bee_tag(a, e, "angry_at") is None
    run_command(a, f"summon tnt {SPAWN[0] + 8.2} {y} {z + 0.5} {{fuse:1s}}")
    got = step_game(a, 4)
    assert got.get(hive) == 0, got
    assert _bee_tag(a, e, "angry_at") == alice
    run_command(a, "kill @e[type=!player]")

    run_command(a, "gamerule minecraft:mob_griefing false")
    hive, gate = (x + 4, y, z + 3), (x + 5, y, z + 3)
    setblock(a, (hive[0], y - 1, hive[2]), "stone")
    setblock(a, hive, "beehive[facing=west]")
    setblock(a, gate, "oak_fence_gate")
    e = _mob(a, "kBee", f"summon bee {x + 7.5} {y + 1} {z + 6.5} {{{BEE_STILL}}}")
    step_game(a, 5)
    assert _bee_tag(a, e, "angry_at") is None
    _charge(a, (hive[0] + 0.5, y + 2.2, hive[2] + 0.5), "0.0d,-1.0d,0.0d", kind="breeze_wind_charge")
    got = step_game(a, 4)
    assert hive not in got and gate not in got, got
    assert _bee_tag(a, e, "angry_at") == alice


@test()
def bee_is_angry_at_who_takes_its_honey(srv: Server):
    """BeehiveBlock.useItemOn: whoever takes the honey of a hive with bees in it, and no smoke under it, has them after them - those
    that come out within four blocks, and every bee about the hive that is after nobody (angerNearbyBees). With smoke nobody comes
    out and nobody is angry. One that is broken over smoke lets out bees that stay out of hives for twenty seconds. A burst of wind
    at a hive that breaks nothing angers those about it too (onExplosionHit)."""
    a, (x, y, z) = _bee_start(srv)
    at = (x + 2, y, z)
    run_command(a, f"tp Alice {x + 0.5} {y} {z + 0.5}")
    settle(a)
    change_mode(a, "gamemode survival")
    run_command(a, "give @s shears")
    hold(a, 0)
    STILL = BEE_STILL.replace("NoGravity:1b,", "")
    inside = '{entity_data:{id:"minecraft:bee",%s},ticks_in_hive:0,min_ticks_in_hive:100000}' % STILL
    ints = struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid("Alice")))
    alice = "[I; %d, %d, %d, %d]" % ints
    # (One that comes out beside her may have stung her by the time it is asked, and is angry no more.)
    after_her = lambda: sorted(_bee_tag(a, e, "angry_at") == alice or bool(_bee_flags(e) & BEE_STUNG) for e in of_type(a, "kBee").values())

    def full(under: str) -> None:
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        setblock(a, at, "air")
        setblock(a, (at[0], y - 1, z), under)
        setblock(a, at, f"beehive[facing=west,honey_level=5]{{bees:[{inside}]}}")
        _mob(a, "kBee", f"summon bee {x + 5.5} {y + 1} {z + 0.5} {{{BEE_STILL}}}")
        step_game(a, 1)

    full("campfire[lit=true]")
    click(a, at, 1, seq=1)
    got = collect(a)
    assert got.get(at) == mc.BLOCK["kBeehive"] + 6 * 2, got        # (facing west, no honey)
    step_game(a, 3)
    assert after_her() == [False], "smoke calms them"
    assert block_data(srv, at, "bees") != "[]"

    full("stone")
    click(a, at, 1, seq=2)
    step_game(a, 3)
    assert after_her() == [True, True], "the one that came out, and the one that was there"

    # Broken, over smoke.
    full("campfire[lit=true]")
    dig(a, at, 3)
    mine_for(a, at, 95)
    dig(a, at, 4, STOP_DESTROY)
    collect(a)
    bees = [_bee_tag(a, e, "CannotEnterHiveTicks") for e in of_type(a, "kBee").values()]
    assert sorted(bees) in (["0", "400"],), bees
    step_game(a, 3)
    assert after_her() == [True, True]
    step_game(a, 10)
    assert "387" in [_bee_tag(a, e, "CannotEnterHiveTicks") for e in of_type(a, "kBee").values()]

    # A burst of wind.
    full("stone")
    step_game(a, 5)
    assert after_her() == [False]
    _charge(a, (at[0] + 0.5, y + 2.2, z + 0.5), "0.0d,-1.0d,0.0d")
    got = step_game(a, 4)
    assert at not in got, "it breaks nothing"
    assert after_her() == [True]


@test()
def bee_hive_is_left_by_the_rule(srv: Server):
    """BeehiveBlock.playerWillDestroy: a hive with a bee in it that a creative player breaks is left as an item - while blocks drop
    (block_drops)."""
    a, (x, y, z) = _bee_start(srv)
    at = (x + 2, y, z)
    for seq, (drops, left) in enumerate((("false", 0), ("true", 1)), 1):
        run_command(a, f"gamerule minecraft:block_drops {drops}")
        setblock(a, at, f"beehive{{bees:[{_bee_inside(least=100000)}]}}")
        dig(a, at, seq)
        collect(a)
        step_game(a, 2)
        assert len(items_of(a, "kBeehive")) == left, drops
        assert not of_type(a, "kBee")


@test()
def bee_that_is_poisoned_by_a_flower(srv: Server):
    """Bee.mobInteract: a wither rose or an open eyeblossom in the hand is used up and does what it does to the bee - any other flower
    is its food. EyeblossomBlock.entityInside: a bee in an open one is poisoned, but in peace; one in one that is shut is not."""
    a, (x, y, z) = _bee_start(srv)
    e = _mob(a, "kBee", f"summon bee {x + 2.5} {y + 1} {z + 0.5} {{{BEE_STILL}}}")
    step_game(a, 1)
    change_mode(a, "gamemode survival")
    run_command(a, "give @s wither_rose 2")
    run_command(a, "give @s open_eyeblossom 2")
    run_command(a, "give @s poppy 2")
    effects = lambda e: _bee_tag(a, e, "active_effects") or ""
    for slot, (item, effect, ticks) in enumerate((("kWitherRose", "wither", 40), ("kOpenEyeblossom", "poison", 25))):
        hold(a, slot)
        settle(a)
        _use_on(a, e, None)
        assert server_menu(a)[36 + slot] == plain(item, 1), server_menu(a)[36 + slot]
        assert f'"minecraft:{effect}"' in effects(e) and f"duration: {ticks}" in effects(e), effects(e)
        assert _bee_tag(a, e, "InLove") == "0"
    hold(a, 2)
    settle(a)
    _use_on(a, e, None)
    assert int(_bee_tag(a, e, "InLove")) > 0 and server_menu(a)[38] == plain("kPoppy", 1)
    run_command(a, "kill @e[type=bee]")

    # In the flowers.
    for i, (flower, poisoned) in enumerate((("open_eyeblossom", True), ("closed_eyeblossom", False), ("wither_rose", None))):
        setblock(a, (x + 3 + 2 * i, y, z), flower)
        e = _mob(a, "kBee", f"summon bee {x + 3.5 + 2 * i} {y + 0.1} {z + 0.5} {{{BEE_STILL}}}")
        step_game(a, 3)
        assert ("poison" in effects(e)) == bool(poisoned), (flower, effects(e))
        assert ("wither" in effects(e)) == (poisoned is None), (flower, effects(e))
    run_command(a, "kill @e[type=bee]")
    run_command(a, "difficulty peaceful")
    e = _mob(a, "kBee", f"summon bee {x + 3.5} {y + 0.1} {z + 0.5} {{{BEE_STILL}}}")
    step_game(a, 3)
    assert "poison" not in effects(e)


@test()
def bee_grows_what_it_flies_over(srv: Server):
    """BeeGrowCropGoal: with nectar, and a hive to bring it to, what is one or two blocks under it is a stage older now and then - ten
    in all from one flower. Wheat, a stem, a bush of sweet berries; cave vines have berries."""
    a, (x, y, z) = _bee_start(srv)
    hive = (x + 10, y + 1, z + 10)
    # (Full: who has no hive would find this one, had it room.)
    setblock(a, hive, "beehive{bees:[%s]}" % ",".join([_bee_inside(least=100000)] * 3))
    kinds = {}
    for i, (block, under, up) in enumerate((("wheat[age=2]", "farmland", 1), ("melon_stem[age=6]", "farmland", 1),
                                            ("sweet_berry_bush[age=1]", "grass_block", 1), ("cave_vines[berries=false]", None, 2))):
        at = (x + 2 + 2 * i, y, z)
        if under:
            setblock(a, (at[0], y - 1, z), under)
        else:
            setblock(a, (at[0], y + 1, z), "stone")
        setblock(a, at, block)
        # (Nine of its ten are grown.)
        e = _mob(a, "kBee", f"summon bee {at[0] + 0.5} {y + up + 0.2} {z + 0.5} {{{BEE_STILL},HasNectar:1b,"
                            f"CropsGrownSincePollination:9,hive_pos:[I;{hive[0]},{hive[1]},{hive[2]}]}}")
        kinds[at] = (e, block)
    # One without a hive, one without nectar, one that has grown ten: nothing.
    idle = []
    for i, more in enumerate(("HasNectar:1b", "", "HasNectar:1b,CropsGrownSincePollination:10")):
        at = (x + 2 + 2 * i, y, z + 3)
        setblock(a, (at[0], y - 1, at[2]), "farmland")
        setblock(a, at, "carrots[age=0]")
        where = "" if i == 0 else f",hive_pos:[I;{hive[0]},{hive[1]},{hive[2]}]"
        _mob(a, "kBee", f"summon bee {at[0] + 0.5} {y + 1.2} {at[2] + 0.5} {{{BEE_STILL}{',' + more if more else ''}{where}}}")
        idle.append(at)
    mark, grown = len(a.level_events), {}
    for _ in range(40):
        for at, state in step_game(a, 20).items():
            if at in kinds or at in idle:
                assert at not in grown, (at, "it grows once")
                grown[at] = state
        if len(grown) == len(kinds):
            break
    assert set(grown) == set(kinds), (grown, kinds)
    step_game(a, 60)
    events = sorted(v[1:3] for v in a.level_events[mark:] if v[0] == BEE_LEVEL_EVENT)
    assert events == sorted((at, 15) for at in kinds), events
    assert grown[(x + 2, y, z)] == mc.BLOCK["kWheat"] + 3 and grown[(x + 6, y, z)] == mc.BLOCK["kSweetBerryBush"] + 2, grown
    assert {_bee_tag(a, e, "CropsGrownSincePollination") for e, _ in kinds.values()} == {"10"}


@test()
def bee_goes_in_where_there_is_room(srv: Server):
    """BeeEnterHiveGoal: a bee with nectar beside its hive goes in - off its lead, which drops -; into one with three in it it does
    not, and it forgets that hive; nor into one with a fire beside it; nor does one that a calm hive let out, for its time."""
    a, (x, y, z) = _bee_start(srv)
    long = _bee_inside(least=100000)
    run_command(a, "gamerule minecraft:fire_spread_radius_around_player 0")

    def beside(i: int, bees: list, more: str = "") -> tuple:
        at = (x + 3, y, z - 6 + 4 * i)
        setblock(a, at, f"beehive[facing=west]{{bees:[{','.join(bees)}]}}")
        e = _mob(a, "kBee", f"summon bee {at[0] - 0.8} {y + 0.3} {at[2] + 0.5} {{{BEE_STILL},HasNectar:1b,"
                            f"hive_pos:[I;{at[0]},{at[1]},{at[2]}]{more}}}")
        return at, e

    setblock(a, (x + 1, y, z - 8), "oak_fence")
    first, led = beside(0, [long, long], f",leash:[I;{x + 1},{y},{z - 8}]")
    full, late = beside(1, [long, long, long])
    burns, warm = beside(2, [])
    setblock(a, (burns[0] + 1, y - 1, burns[2]), "netherrack")
    setblock(a, (burns[0] + 1, y, burns[2]), "fire")
    calm, waits = beside(3, [], ",CannotEnterHiveTicks:60")
    step_game(a, 6)
    assert led.id not in a.entities and block_data(srv, first, "bees").count("entity_data") == 3
    assert len(items_of(a, "kLead")) == 1 and "leash" not in block_data(srv, first)
    # (It looks for another at once: BeeLocateHiveGoal.)
    assert late.id in a.entities and _bee_tag(a, late, "hive_pos") != "[I; %d, %d, %d]" % full
    assert block_data(srv, full, "bees").count("entity_data") == 3
    assert warm.id in a.entities and _bee_tag(a, warm, "hive_pos") is not None
    assert waits.id in a.entities
    step_game(a, 60)
    assert waits.id not in a.entities and block_data(srv, calm, "bees").count("entity_data") == 1


@test()
def bee_finds_a_hive_and_gives_up_on_a_flower(srv: Server):
    """BeeLocateHiveGoal: one with nectar and no hive takes the nearest with room, within twenty blocks. findNearbyFlower: behind
    glass, with more flowers about it than it tries in a look, a bee has no flower - and has one once there is one with it. What
    flies is heard by a sculk sensor (Bee.isFlapping: in every other tick off the ground)."""
    a, (x, y, z) = _bee_start(srv)
    long = _bee_inside(least=100000)
    setblock(a, (x + 4, y, z), f"beehive{{bees:[{long},{long},{long}]}}")
    setblock(a, (x + 9, y, z), "bee_nest")
    setblock(a, (x + 14, y, z), "beehive")
    e = _mob(a, "kBee", f"summon bee {x + 2.5} {y + 1} {z + 0.5} {{{BEE_STILL},HasNectar:1b}}")
    step_game(a, 4)
    assert _bee_tag(a, e, "hive_pos") == "[I; %d, %d, %d]" % (x + 9, y, z)
    run_command(a, "kill @e[type=bee]")

    # A room of glass, three blocks each way, in a field of flowers.
    fx, fz = x + 8, z + 12
    run_command(a, f"fill {fx - 4} {y} {fz - 4} {fx + 4} {y} {fz + 4} dandelion")
    run_command(a, f"fill {fx - 2} {y} {fz - 2} {fx + 2} {y + 4} {fz + 2} glass hollow")
    run_command(a, f"fill {fx - 2} {y - 1} {fz - 2} {fx + 2} {y - 1} {fz + 2} dirt")
    # (It stays in the middle. One that flies about in there and comes to rest in a corner has a flower outside for its own in one run
    # of thirty, on this server; whether on vanilla's is not looked at yet.)
    shut = _mob(a, "kBee", f"summon bee {fx + 0.5} {y + 1.5} {fz + 0.5} {{{BEE_STILL}}}")
    step_game(a, 300)
    assert (at := _bee_tag(a, shut, "flower_pos")) is None, (at, shut.pos)
    setblock(a, (fx, y, fz), "grass_block")
    setblock(a, (fx, y + 1, fz), "dandelion")
    step_game(a, 80)
    assert _bee_tag(a, shut, "flower_pos") == "[I; %d, %d, %d]" % (fx, y + 1, fz)
    run_command(a, "kill @e[type=bee]")

    ear = (x - 6, y, z)
    setblock(a, ear, "sculk_sensor")
    step_game(a, 40)
    _mob(a, "kBee", f"summon bee {ear[0] + 0.5} {y + 3} {z + 0.5}")
    for _ in range(20):
        if ear in step_game(a, 5):
            break
    else:
        raise AssertionError("nobody heard it fly")
