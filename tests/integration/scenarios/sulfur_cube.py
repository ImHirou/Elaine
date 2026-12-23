# SPDX-License-Identifier: GPL-3.0-or-later
# The sulfur cube (src/server/mobs/mob_sulfur_cube.cpp): its two sizes and its young, the block it swallows and what that makes of it - a
# ball that is kicked, pushed and borne by water, that burns or blows up -, and how it goes to a block. (How a cube hops, what it is heard
# with and who sits on it: cubes.py, whose helpers are used here. A bucket and it: the BUCKETED of run.py.)

SULFUR_BODY = mc.EQUIPMENT_SLOT["kBody"]
SULFUR_FUSE = mc.SULFUR_CUBE_DATA["kMaxFuse"]
SULFUR_BABY = mc.AGEABLE_DATA["kBaby"]
BALL = "@e[tag=ball,limit=1]"


def _sulfur_start(srv: Server) -> Client:
    """monster_start, in a game that takes a step as soon as it is told to: the ticks are counted, one step at a time."""
    a = monster_start(srv)
    run_command(a, "tick rate 1000")
    return a


def _sulfur(a: Client, at: tuple, block: str | None = None, more: str = ""):
    """A sulfur cube of a tag - of size one if `more` does not say another, and grown if it does not say an age - with `block` in it, three
    ticks old: it stands, and the block has made of it what it makes."""
    said = ([f'equipment:{{body:{{id:"minecraft:{block}"}}}}'] if block else []) + ([more] if more else [])
    e = _mob(a, "kSulfurCube", f"summon sulfur_cube {at[0]} {at[1]} {at[2]} {{{','.join(said)}}}")
    step_game(a, 3)
    return e


def _sulfur_gone(a: Client) -> None:
    """Whatever is no player is gone - one that is killed, and what it leaves behind."""
    for _ in range(2):
        run_command(a, "kill @e[type=!player]")
        step_game(a, 21)
    settle(a)
    assert not of_type(a, "kSulfurCube"), a.entities


def _sulfur_fuse(e) -> int:
    return e.data.get(SULFUR_FUSE, (0, -1))[1]


def _sulfur_block(e) -> tuple | None:
    """What a client is shown in one."""
    held = e.equipment.get(SULFUR_BODY)
    return held if held and held[0] else None


def _sulfur_speed(a: Client) -> tuple:
    """The velocity of the ball, to the last bit."""
    return tuple(float(v.strip().rstrip("d")) for v in _entity_tag(a, BALL, "Motion").strip("[]").split(","))


def _sulfur_heard(a: Client, name: str, mark: int) -> list:
    """(source, volume, pitch) of every such sound since."""
    return [(s[1], s[3], s[4]) for s in a.sounds[mark:] if s[0] == mc.SOUND[name]]


def _sulfur_is(a: Client, e, size: int, young: bool, health: float) -> None:
    """SulfurCube.setCubeMobHealth: "4 * actualSize"; AbstractCubeMob.setSize: "0.2f + 0.1f * (float) actualSize"."""
    assert _size_shown(e) == size and bool(e.data.get(SULFUR_BABY, (0, False))[1]) == young, (size, young, e.data)
    assert _attribute(a, [e], "max_health base get") == [4.0 * size], size
    assert _attribute(a, [e], "movement_speed base get") == [f32(f32(0.2) + f32(f32(0.1) * size))], size
    assert _entity_tag(a, _by_uuid(e), "Health") == f"{health}f", (size, health)


@test()
def sulfur_cubes_are_of_two_sizes(srv: Server):
    """SulfurCube.setSpawnSize: what a command or an egg makes is of size two and grown, what an egg makes of a grown one is of size one and
    young; a tag says any size (one that says none: one) and lets one of size one be grown. AgeableMob's age: a young one that has waited is
    of size two, with all the health of that (ageBoundaryReached)."""
    a = _sulfur_start(srv)
    x, y, z = SPAWN
    said = _ask_all(a, [f"summon sulfur_cube {x + 3 + i % 6 * 2} {y} {z - 6 + i // 6 * 2}" for i in range(30)])
    assert all(m["translate"] == "commands.summon.success" for m in said), said
    settle(a)
    made = list(of_type(a, "kSulfurCube").values())
    assert len(made) == 30 and {_size_shown(e) for e in made} == {2} and not any(e.data.get(SULFUR_BABY, (0, False))[1] for e in made)
    _sulfur_is(a, made[0], 2, False, 8.0)
    _sulfur_gone(a)

    for said, size, young in (("", 1, False), ("Size:0", 1, False), ("Size:1", 2, False), ("Size:0,Age:-24000", 1, True)):
        e = _sulfur(a, (x + 3, y, z), None, f"NoAI:1b{',' if said else ''}{said}")
        _sulfur_is(a, e, size, young, 4.0 * size)
        _sulfur_gone(a)

    # An egg on the ground, and the same on who came of it.
    give(a, 36, I["kSulfurCubeSpawnEgg"], 2)
    hold(a, 0)
    click(a, (int(x) + 2, int(y) - 1, int(z)), 1, 1)
    collect(a)
    (grown,) = of_type(a, "kSulfurCube").values()
    _sulfur_is(a, grown, 2, False, 8.0)
    _use_on(a, grown, I["kSulfurCubeSpawnEgg"])
    settle(a)
    (small,) = [e for e in of_type(a, "kSulfurCube").values() if e.id != grown.id]
    _sulfur_is(a, small, 1, True, 4.0)
    assert _entity_tag(a, _by_uuid(small), "Age") == "-24000"
    _sulfur_gone(a)

    e = _mob(a, "kSulfurCube", f"summon sulfur_cube {x + 3} {y} {z} {{NoAI:1b,Size:0,Age:-6,Health:1f}}")
    assert _until(a, lambda: _size_shown(e) == 2, 8) in (5, 6, 7), e.data
    _sulfur_is(a, e, 2, False, 8.0)


@test()
def sulfur_cubes_hop_until_there_is_a_block_in_them(srv: Server):
    """A sulfur cube hops as a slime does (CubeMobMoveControl: a jump in 21 to 60 ticks), heard as what is no enemy (SoundSource.NEUTRAL).
    With a block in it it has no goals (collectEquipmentChanges: removeAllGoals) and its MoveControl does nothing: it lies there. Shorn it
    has all of them again (registerGoals), and is off."""
    a = _sulfur_start(srv)
    x, y, z = SPAWN
    for size, jump, squish, higher in ((1, "kEntitySmallSulfurCubeJump", "kEntitySmallSulfurCubeSquish", 1.4),
                                       (2, "kEntitySulfurCubeJump", "kEntitySulfurCubeSquish", 0.8)):
        _sulfur(a, (x + 4, y, z), None, f"Size:{size - 1},Tags:[ball]")
        up, down, _ = _cube_heard(a, 260, jump, squish)
        assert len(up) >= 3 and len(down) >= 2, (size, up, down)
        assert all(source == NEUTRAL_SOURCE and volume == f32(f32(0.4) * size) for _, source, volume, _ in up + down), (up, down)
        assert all(0.8 * higher - 1e-5 <= pitch <= 1.2 * higher + 1e-5 for *_, pitch in up), up
        waited = _cube_waits(up, down)
        assert waited and all(21 <= wait <= 60 for wait in waited), (size, waited)
        _sulfur_gone(a)

    e = _sulfur(a, (x + 3, y, z), "stone", "Size:1,Tags:[ball]")
    there, mark = _lies(a, BALL), len(a.sounds)
    step_game(a, 130)
    assert _lies(a, BALL) == there and not _running(a, e) and len(a.sounds) == mark, (_lies(a, BALL), _running(a, e), a.sounds[mark:])
    _use_on(a, e, I["kShears"])
    assert _until(a, lambda: "CubeMobKeepOnJumpingGoal" in _running(a, e), 4) is not None, _running(a, e)
    assert _until(a, lambda: _lies(a, BALL)[1] > there[1] + 0.4, 70) is not None, _lies(a, BALL)


@test()
def sulfur_cubes_leave_two_young_ones_and_their_block(srv: Server):
    """SulfurCube.getSplitCount, setUpSplitCube: one of size two that dies is two of size one when its death is over, both young and with no
    block; and the block it was given lies there whoever killed it (setGuaranteedDrop). It is worth a point or two."""
    a = _sulfur_start(srv)
    x, y, z = SPAWN
    e = _sulfur(a, (x + 3, y, z), None, 'Size:1,NoAI:1b,CustomName:"Blob",Tags:[ball]')
    _use_on(a, e, I["kStone"])
    step_game(a, 1)
    settle(a)
    assert _sulfur_block(e) == plain("kStone") and "body: 2.0f" in _entity_tag(a, BALL, "drop_chances"), e.equipment
    said = said_one(a, f"damage {BALL} 100 minecraft:magic by @s")
    assert said["translate"] == "commands.damage.success", said
    settle(a)
    assert sum(orb.data[mc.ORB_DATA["kValue"]][1] for orb in of_type(a, "kExperienceOrb").values()) in (1, 2), of_type(a, "kExperienceOrb")
    assert len(items_of(a, "kStone")) == 1
    step_game(a, 19)
    assert list(of_type(a, "kSulfurCube")) == [e.id]
    step_game(a, 1)
    parts = list(of_type(a, "kSulfurCube").values())
    assert e.id not in a.entities and len(parts) == 2, parts
    # (Its width is 0.98, and a quarter of that to either side; north of where it was, for there are but two.)
    where = sorted(part.spawned[0] for part in parts)
    due = [(x + 3 + side * 0.245, y + 0.5, z - 0.245) for side in (-1, 1)]
    assert all(math.dist(p, q) < 1e-6 for p, q in zip(where, due)), (where, due)
    for part in parts:
        _sulfur_is(a, part, 1, True, 4.0)
        assert _sulfur_block(part) is None and 'CustomName: "Blob"' in _cube_tag(a, part), part.equipment
    assert not {_entity_tag(a, _by_uuid(part), "Age") for part in parts} - {"-24000"}


@test()
def a_sulfur_cube_is_what_its_block_makes_of_it(srv: Server):
    """SulfurCubeArchetype.attributeModifiers (data/minecraft/sulfur_cube_archetype): stone, wool, planks and iron each make another ball of
    it, and nothing in it none. A block for another: the one it had lies on top of it, and the new one is what it is from there on
    (equipItem: collectEquipmentChanges at once) - before it has ticked."""
    a = _sulfur_start(srv)
    x, y, z = SPAWN
    # (An explosion's push nothing makes larger - that attribute is nought at the least -, a blow's is by a ball of wool.)
    names = ("knockback_resistance", "explosion_knockback_resistance", "bounciness", "friction_modifier", "air_drag_modifier")
    makes = {None: (0.0, 0.0, 0.0, 1.0, 1.0),
             "stone": (0.4000000059604645, 0.4000000059604645, 0.6000000238418579, 1.0 + -0.699999988079071, 1.0 + -0.9499999992549419),
             "white_wool": (-1.0, 0.0, 1.0, 1.0 + -0.699999988079071, 1.0 + 0.7999999523162842),
             "oak_planks": (-2.0, 0.0, 0.8999999761581421, 1.0 + -0.699999988079071, 1.0 + -0.9900000002235174),
             "iron_block": (0.5, 0.5, 0.4000000059604645, 1.0 + -0.5999999940395355, 1.0 + -0.8999999985098839)}
    for block, is_ in makes.items():
        e = _sulfur(a, (x + 3, y, z), block, "NoAI:1b,Tags:[ball]")
        got = tuple(_attribute(a, [e], f"{name} get")[0] for name in names)
        assert got == is_, (block, got, is_)
        _sulfur_gone(a)

    e = _sulfur(a, (x + 3, y, z), None, "Size:1,NoAI:1b,Tags:[ball]")
    makes_of_it = lambda: tuple(_attribute(a, [e], f"{name} get")[0] for name in names)      # noqa: E731
    mark = len(a.sounds)
    _use_on(a, e, I["kWhiteWool"])
    assert makes_of_it() == makes[None] and _sulfur_heard(a, "kEntitySulfurCubeAbsorb", mark) == [(NEUTRAL_SOURCE, 1.0, 1.0)]
    step_game(a, 1)
    settle(a)
    assert makes_of_it() == makes["white_wool"] and _sulfur_block(e) == plain("kWhiteWool")
    _use_on(a, e, I["kStone"])
    assert makes_of_it() == makes["stone"]
    settle(a)
    (wool,) = items_of(a, "kWhiteWool")
    assert abs(wool.spawned[0][1] - (y + 0.98)) < 1e-6 and not items_of(a, "kStone"), wool.spawned
    # One of the same it does not take; what is no block of theirs neither.
    for item in ("kStone", "kDiamond"):
        mark = len(a.sounds)
        _use_on(a, e, I[item])
        assert not _sulfur_heard(a, "kEntitySulfurCubeAbsorb", mark), item
    step_game(a, 1)
    _use_on(a, e, I["kShears"])
    step_game(a, 1)
    settle(a)
    assert makes_of_it() == makes[None] and _sulfur_block(e) is None and len(items_of(a, "kStone")) == 1
    assert _entity_tag(a, BALL, "pickup_timer") == "100"        # (NoAI: nothing counts it down)


@test()
def a_sulfur_cube_with_a_block_is_kicked(srv: Server):
    """SulfurCube.knockback, of a blow: how hard it flies goes by its block and the root of the damage, and by where on it the look was - over
    it a level one, which takes from its height and gives to its way -; it is not hurt, and heard to be hit as its block is. (The numbers
    are of the jar's expressions in float, by a program of their own: tests/unit/mobs/sulfur_cube_test.cpp has more of them.) With no
    block it is hurt, as anybody."""
    a = _sulfur_start(srv)
    x, y, z = SPAWN
    at = (x, y, z + 3)
    for block, weapon, pitch, kick, sound in (
            ("stone", None, 0.0, (0.0, 0.05760000050067901, 0.0989999994635582), "kEntitySulfurCubeSlowBouncyHit"),
            ("tnt", "kDiamondSword", 20.6, (0.0, 0.5714822888374328, 0.8103266954421997), "kEntitySulfurCubeExplosiveHit")):
        e = _sulfur(a, at, block, "Size:1,Tags:[ball]")
        if weapon:
            give(a, 36, I[weapon])
        hold(a, 0 if weapon else 8)
        look(a, 0.0, pitch)
        settle(a, ticks=30)     # (her arm rests; the game stands still)
        had, mark, hits = _sulfur_speed(a), len(a.sounds), len(a.damage_events)
        a.send_together(("attack", varint(e.id)), ("punch",))
        settle(a)
        got = tuple(p - q for p, q in zip(_sulfur_speed(a), had))
        assert all(abs(p - q) < 1e-6 for p, q in zip(got, kick)), (block, got, kick)
        assert _entity_tag(a, BALL, "Health") == "8.0f" and not a.damage_events[hits:], a.damage_events[hits:]
        assert _sulfur_heard(a, sound, mark) == [(NEUTRAL_SOURCE, 1.0, 1.0)], a.sounds[mark:]
        if block == "tnt":      # ...and off it goes: 0.81 a tick, of which its air takes three hundredths
            step_game(a, 12)
            assert _lies(a, BALL)[2] > at[2] + 6 and _sulfur_fuse(e) == -1, _lies(a, BALL)
            mark = len(a.sounds)
            step_game(a, 60)
            assert _sulfur_heard(a, "kEntitySulfurCubeBounce", mark), a.sounds[mark:]
        _sulfur_gone(a)

    e = _sulfur(a, at, None, f"Size:1,Tags:[ball],{NO_SPEED}")
    hold(a, 8)
    settle(a, ticks=30)
    a.send_together(("attack", varint(e.id)), ("punch",))
    settle(a)
    assert _entity_tag(a, BALL, "Health") == "7.0f" and a.damage_events[-1][:2] == (e.id, mc.DAMAGE_TYPE["minecraft:player_attack"])


@test()
def a_sulfur_cube_with_a_block_is_spared_by_most(srv: Server):
    """SulfurCube.hurtServer: what #sulfur_cube_with_block_immune_to names does nothing to one with a block in it - and is said to have hit it
    all the same (it returns true) -, the rest hurts it, and all of it hurts one that has none."""
    a = _sulfur_start(srv)
    x, y, z = SPAWN
    kinds = {"mob_attack": True, "arrow": True, "cactus": True, "fall": True, "falling_anvil": True, "freeze": True, "sulfur_cube_hot": True,
             "explosion": True, "magic": False, "drown": False, "in_fire": False, "generic": False}
    for block in ("stone", None):
        holds = f',equipment:{{body:{{id:"minecraft:{block}"}}}}' if block else ""
        _ask_all(a, [f"summon sulfur_cube {x + 3 + i % 4 * 2} {y} {z - 3 + i // 4 * 2} {{Size:1,NoAI:1b,Tags:[{kind}]{holds}}}"
                     for i, kind in enumerate(kinds)])
        step_game(a, 2)
        said = _ask_all(a, [f"damage @e[tag={kind},limit=1] 3 minecraft:{kind}" for kind in kinds])
        assert all(m["translate"] == "commands.damage.success" for m in said), (block, said)
        health = [shown(m["with"][-1]) for m in _ask_all(a, [f"data get entity @e[tag={kind},limit=1] Health" for kind in kinds])]
        assert health == ["8.0f" if spares and block else "5.0f" for spares in kinds.values()], (block, dict(zip(kinds, health)))
        _sulfur_gone(a)


@test()
def a_sulfur_cube_with_a_block_is_pushed_on(srv: Server):
    """SulfurCube.playerPush: whoever walks into one, less than 1.3 from its middle, gives it a push the way they come: twice as fast as they
    go times three tenths, by what it resists, and a little up off the ground - in each tick they are there -, which is heard once in
    fourteen ticks. The game stands still: it gathers what it is given. One without a block is not pushed so."""
    a = _sulfur_start(srv)
    x, y, z = SPAWN
    at = (x, y, z + 3)
    once = (0.0, 0.07768800617408765, 0.25896001029014587)     # of a step of 0.2158, by the jar's expressions

    def walks_up() -> tuple:
        """From out of its reach (1.3158) into it (1.1), in one step; then she stands. What that gave the ball."""
        a.send("move_player_pos", struct.pack(">dddB", x, y, at[2] - 1.3158, 1))
        for _ in range(2):
            a.send("client_tick_end")
        settle(a)
        had = _sulfur_speed(a)
        a.send("move_player_pos", struct.pack(">dddB", x, y, at[2] - 1.1, 1))
        settle(a, ticks=2)
        for _ in range(2):      # (a client's tick in which it did not move: it is as fast as nothing)
            a.send("client_tick_end")
        settle(a)
        return tuple(p - q for p, q in zip(_sulfur_speed(a), had))

    _sulfur(a, at, "tnt", "Size:1,Tags:[ball]")
    mark = len(a.sounds)
    got = walks_up()
    times = round(got[2] / once[2])
    assert times >= 1 and all(abs(p - times * q) < 1e-6 for p, q in zip(got, once)), (got, times)
    assert _sulfur_heard(a, "kEntitySulfurCubeExplosivePush", mark) == [(NEUTRAL_SOURCE, 1.0, 1.0)], a.sounds[mark:]
    step_game(a, 5)
    assert _lies(a, BALL)[2] > at[2] + 0.5, _lies(a, BALL)
    a.send("move_player_pos", struct.pack(">dddB", x, y, z, 1))
    _sulfur_gone(a)

    _sulfur(a, at, None, f"Size:1,Tags:[ball],{NO_SPEED},NoAI:1b")
    assert walks_up() == (0.0, 0.0, 0.0)
    a.send("move_player_pos", struct.pack(">dddB", x, y, z, 1))
    _sulfur_gone(a)

    # Who sits on something pushes with that: by its place, by its height - a ball a block up is over the back of a pig, and before the
    # chest of who sits on it -, as fast as it had gone when its tick began (Entity.computeSpeed), and about half as hard (0.16 for 0.3).
    # A pig that a player sits on ticks in a game that stands still (TickRateManager.isEntityFrozen), the ball does not: it gathers what
    # it is given while the pig slides up to it. That comes within reach with its third tick, so all it has gone since its first is in
    # there. (It stands on the ground as it comes, and is pressed to it as anybody who stands is: in the air it would slide further, and
    # into the ball.)
    for up in (0, 1):
        _sulfur(a, (x, y + up, z + 3), "tnt", "Size:1,NoAI:1b,Tags:[ball]")
        _mob(a, "kPig", f"summon pig {x} {y} {z + 1} {{Tags:[under],{NO_SPEED},OnGround:1b,Motion:[0.0d,-0.0784d,0.4d]}}")
        run_command(a, "ride @s mount @e[tag=under,limit=1]")
        settle(a, ticks=40)
        went = _lies(a, "@e[tag=under,limit=1]")[2] - (z + 1 + 0.4)
        given = _sulfur_speed(a)
        assert 0.4 < went < 0.5 and abs(given[2] - (2.0 * (went * 2.0 * f32(0.16)) if up == 0 else 0.0)) < 1e-6, (up, went, given)
        run_command(a, "ride @s dismount")
        run_command(a, f"tp @s {x} {y} {z}")
        _sulfur_gone(a)


@test()
def a_sulfur_cube_bounces_and_makes_no_steps(srv: Server):
    """BOUNCINESS, and AbstractCubeMob.tick: one with planks in it that falls five blocks comes up again nine tenths as fast as it came down,
    more than once - one with wool in it, which the air holds up, not half a block -, and is heard to each time it comes down
    (SULFUR_CUBE_BOUNCE); one that slides over the ground is not heard to step (playStepSound: "if (!hasBodyItem())")."""
    a = _sulfur_start(srv)
    x, y, z = SPAWN
    for block, least, most in (("oak_planks", 3.0, 5.0), ("white_wool", 0.3, 0.6)):
        _sulfur(a, (x + 3, y + 5, z), block, "Size:1,Tags:[ball]")
        highs, down = [], 0
        for _ in range(100):
            mark = len(a.sounds)
            step_game(a, 1)
            down += len(_sulfur_heard(a, "kEntitySulfurCubeBounce", mark))
            highs.append(_lies(a, BALL)[1] - y)
        lows = [i for i in range(1, len(highs) - 1) if highs[i] <= highs[i - 1] and highs[i] < highs[i + 1]]
        tops = [max(highs[i:j]) for i, j in zip(lows, lows[1:])]        # (between one time that it came down and the next)
        assert len(tops) >= 2 and down >= 3 and least < tops[0] < most and tops == sorted(tops, reverse=True), (block, lows, tops, down)
        _sulfur_gone(a)

    # Packed ice slides (friction_modifier 0.05, air_drag_modifier 0.01): of the speed an arrow gives it it keeps 0.98 * 0.9991 a tick,
    # where grass takes four tenths from anybody. (computeModifiedFriction: "1 - (1 - friction) * modifier".)
    _sulfur(a, (x + 3, y, z), "packed_ice", "Size:1,Tags:[ball]")
    del a.step_sounds[:]
    run_command(a, f"summon arrow {x + 3} {y + 0.5} {z - 1.5} {{Motion:[0.0d,0.0d,2.0d]}}")
    step_game(a, 5)
    was = _sulfur_speed(a)[2]
    step_game(a, 40)
    kept = _sulfur_speed(a)[2] / was
    assert was > 0.02 and abs(kept - (0.98 * 0.9991) ** 40) < 1e-5, (was, kept)
    assert _lies(a, BALL)[2] > z + 1.0 and not [s for s in a.step_sounds if s[1] == NEUTRAL_SOURCE], a.step_sounds


@test()
def a_sulfur_cube_with_tnt_is_lit(srv: Server):
    """SulfurCube.primeTime, by what lights one that holds TNT: flint and steel, which wears by it, and a fire charge, which is used up; fire,
    a burning arrow, a signal at its block; an explosion, with a shorter fuse (PrimedTnt.getRandomShortFuse: 15 to 44 of its 120 ticks).
    Lit, nothing hurts it and no hand does anything to it, and in the tick its fuse is over it blows up, by three, and leaves
    nothing: no block, no smaller ones."""
    a = _sulfur_start(srv)
    x, y, z = SPAWN
    at = (x + 2.5, y, z)

    def ball(more: str = "Size:1"):
        return _sulfur(a, at, "tnt", f"NoAI:1b,Tags:[ball],{more}")

    # ---- a hand, with one thing and with the other
    change_mode(a, "gamemode survival")
    for item, left in (("flint_and_steel", (I["kFlintAndSteel"], 1, {"kDamage": 1})), ("fire_charge", None)):
        e = ball()
        run_command(a, "clear @s")
        run_command(a, f"give @s minecraft:{item}")
        hold(a, 0)
        mark = len(a.sounds)
        _use_on(a, e, None)
        settle(a)
        assert _sulfur_fuse(e) == 120 and _entity_tag(a, BALL, "fuse") == "120", (item, e.data)
        assert len(_sulfur_heard(a, "kEntityTntPrimed", mark)) == 1 and server_menu(a)[36] == left, (item, server_menu(a)[36])
        _sulfur_gone(a)
    change_mode(a, "gamemode creative")

    # ---- it burns down, whatever is done to it
    e = ball()
    _use_on(a, e, I["kFlintAndSteel"])
    spared = failure(tr("commands.damage.invulnerable"))
    said = said_one(a, f"damage {BALL} 5 minecraft:magic")
    assert said == spared, said
    for item in ("kShears", "kStone", "kBucket"):
        _use_on(a, e, I[item])
        step_game(a, 1)
        assert _sulfur_block(e) == plain("kTnt") and e.id in a.entities, (item, e.equipment)
    run_command(a, f"tp @s {x - 8} {y} {z}")
    step_game(a, 116)
    assert _entity_tag(a, BALL, "fuse") == "1" and not a.explosions
    changed = step_game(a, 1)
    settle(a)
    assert e.id not in a.entities and len(a.explosions) == 1 and changed, (a.explosions, changed)
    boom = a.explosions[0]
    # ("getY(0.0625)": a sixteenth of its height over its feet.)
    assert math.dist(boom["center"], (at[0], at[1] + f32(0.98) * 0.0625, at[2])) < 1e-6 and boom["radius"] == 3.0, boom
    step_game(a, 21)
    assert not of_type(a, "kSulfurCube") and not items_of(a, "kTnt") and not of_type(a, "kTnt")
    run_command(a, f"fill {int(x) - 3} {int(y) - 3} {int(z) - 6} {int(x) + 9} {int(y) - 1} {int(z) + 6} stone")
    run_command(a, f"tp @s {x} {y} {z}")
    _sulfur_gone(a)

    # ---- the rule: whoever would light it is told, over the bar
    e = ball()
    run_command(a, "gamerule tnt_explodes false")
    mark = len(a.chat)
    _use_on(a, e, I["kFlintAndSteel"])
    settle(a)
    assert _sulfur_fuse(e) == -1 and ("system", tr("block.minecraft.tnt.disabled"), True) in a.chat[mark:], (e.data, a.chat[mark:])
    run_command(a, "gamerule tnt_explodes true")

    # ---- fire, an explosion
    said = said_one(a, f"damage {BALL} 1 minecraft:in_fire")
    settle(a)
    assert said == spared and _sulfur_fuse(e) == 120, (said, e.data)      # (it is lit first)
    _sulfur_gone(a)
    _ask_all(a, [f'summon sulfur_cube {x + 3 + i} {y} {z} {{NoAI:1b,Tags:[b{i}],equipment:{{body:{{id:"minecraft:tnt"}}}}}}' for i in range(8)])
    step_game(a, 2)
    said = _ask_all(a, [f"damage @e[tag=b{i},limit=1] 1 minecraft:explosion" for i in range(8)])
    settle(a)
    shorts = [_sulfur_fuse(cube) for cube in of_type(a, "kSulfurCube").values()]
    assert all(m["translate"] == "commands.damage.success" for m in said) and len(shorts) == 8, (said, shorts)
    assert all(15 <= fuse <= 44 for fuse in shorts) and len(set(shorts)) > 1, shorts       # (all the same: once in 30^7)
    # (What is dying burns down all the same, and one with a fuse that short goes off before it is gone.)
    run_command(a, "gamerule tnt_explodes false")
    _sulfur_gone(a)
    run_command(a, "gamerule tnt_explodes true")

    # ---- an arrow, and one that burns
    for fire, fuse in (("", -1), (",Fire:200s", 120)):
        e = ball()
        run_command(a, f"summon arrow {at[0]} {at[1] + 0.5} {at[2] - 1.5} {{Motion:[0.0d,0.0d,1.5d]{fire}}}")
        assert _until(a, lambda: not of_type(a, "kArrow"), 5) is not None
        settle(a)
        assert _sulfur_fuse(e) == fuse and _entity_tag(a, BALL, "Health") == "8.0f", (fire, e.data)
        _sulfur_gone(a)

    # ---- a signal: beside it; and of the block it is in, which it gives itself (a plate that it lies on)
    here = tuple(math.floor(v) for v in at)
    for block, where in (("redstone_block", (here[0], here[1], here[2] - 1)), ("stone_pressure_plate", here)):
        setblock(a, where, block)
        e = ball("Size:0")
        assert _until(a, lambda: _sulfur_fuse(e) == 120, 25) is not None, (block, e.data)
        setblock(a, where, "air")
        # (Killed while it burns: no smaller ones - which one of size one leaves neither way - and no end of it by its fuse.)
        _sulfur_gone(a)
    e = ball()
    said_one(a, f"damage {BALL} 1 minecraft:in_fire")
    run_command(a, "kill @e[tag=ball]")
    step_game(a, 21)
    assert not of_type(a, "kSulfurCube"), "one that is lit leaves none (getSplitCount)"


@test()
def what_a_sulfur_cube_blows_up(srv: Server):
    """The end of SulfurCube.tickFuse: a blast that is TNT's - it breaks what stands about, but not where mob_griefing is off, and a portal
    too, but not of one that has come through one a while ago (PrimedTnt.USED_PORTAL_DAMAGE_CALCULATOR). One whose block is no TNT has a
    fuse that is over, and that is all."""
    a = _sulfur_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    fx, fz = x + 8, z + 2
    for more, griefs, spares in (("", "true", False), (",PortalCooldown:300", "true", True), ("", "false", True)):
        run_command(a, f"fill {fx - 4} {y - 3} {fz - 6} {fx + 7} {y - 1} {fz + 4} stone")
        run_command(a, f"fill {fx} {y - 1} {fz} {fx + 3} {y + 3} {fz} obsidian")
        run_command(a, f"fill {fx + 1} {y} {fz} {fx + 2} {y + 2} {fz} nether_portal[axis=x]")
        run_command(a, f"gamerule mob_griefing {griefs}")
        mark = len(a.explosions)
        _mob(a, "kSulfurCube", f'summon sulfur_cube {fx + 2} {y} {fz - 1} {{Size:1,NoAI:1b,fuse:2{more},equipment:{{body:{{id:"minecraft:tnt"}}}}}}')
        changed = step_game(a, 2)
        settle(a)
        assert len(a.explosions) == mark + 1 and not of_type(a, "kSulfurCube"), (more, griefs, a.explosions[mark:])
        assert (changed.get((fx + 2, y - 1, fz - 2)) == 0) == (griefs == "true"), (more, griefs, changed)
        assert ((fx + 1, y, fz) in changed, (fx + 2, y, fz) in changed) == (not spares, not spares), (more, griefs, changed)
        run_command(a, "kill @e[type=!player]")
    run_command(a, "gamerule mob_griefing true")
    e = _sulfur(a, (x + 3.5, y, z + 0.5), "stone", "Size:1,NoAI:1b,fuse:5,Tags:[ball]")
    mark = len(a.explosions)
    step_game(a, 20)
    assert e.id in a.entities and _entity_tag(a, BALL, "fuse") == "0" and len(a.explosions) == mark and _sulfur_block(e) == plain("kStone"), e.data


@test()
def a_dispenser_lights_a_sulfur_cube(srv: Server):
    """FlintAndSteelDispenseItemBehavior.tryIgniteExplosiveEntities: before anything else it lights one that holds TNT and is not lit, and
    wears by it; what is lit already, or holds none, it sets a fire under. And DispenseItemBehavior's of TNT: a cube swallows it - where it
    may go off, which is asked first."""
    a = _sulfur_start(srv)
    gun = Gun(a)
    e = _mob(a, "kSulfurCube", f'summon sulfur_cube {gun.middle} {{Size:1,NoAI:1b,Tags:[ball],equipment:{{body:{{id:"minecraft:tnt"}}}}}}')
    step_game(a, 2)
    events, holds, changed = gun.fire("flint_and_steel")
    assert _sulfur_fuse(e) == 120 and gun.front not in changed and events == [DISPENSED, SMOKE], (e.data, changed, events)
    assert '"minecraft:damage": 1' in holds, holds
    _, _, changed = gun.fire("flint_and_steel")
    assert changed.get(gun.front) == mc.BLOCK["kFire"], changed
    setblock(a, gun.front, "air")
    _sulfur_gone(a)
    e = _mob(a, "kSulfurCube", f'summon sulfur_cube {gun.middle} {{Size:1,NoAI:1b,Tags:[ball],equipment:{{body:{{id:"minecraft:stone"}}}}}}')
    step_game(a, 2)
    _, _, changed = gun.fire("flint_and_steel")
    assert _sulfur_fuse(e) == -1 and changed.get(gun.front) == mc.BLOCK["kFire"], (e.data, changed)
    setblock(a, gun.front, "air")
    _sulfur_gone(a)

    # (That it was a success is said of one that was lit, and that it was none of one that was refused; of what a cube swallows neither: so
    # behind one that was refused a cube is fed with a click, until one has been lit again. The brush of a dispenser is such another.)
    for rule, eats, how in (("true", True, DISPENSED), ("false", False, CLICKED), ("true", True, CLICKED), ("true", None, DISPENSED),
                            ("true", True, DISPENSED)):
        run_command(a, f"gamerule tnt_explodes {rule}")
        e = None if eats is None else _mob(a, "kSulfurCube", f"summon sulfur_cube {gun.middle} {{Size:1,NoAI:1b}}")
        events, holds, _ = gun.fire("tnt")
        assert events == [how, SMOKE] and ("minecraft:tnt" in holds) == (eats is False), (rule, eats, events, holds)
        assert len(of_type(a, "kTnt")) == (1 if eats is None else 0), (rule, eats, of_type(a, "kTnt"))
        assert e is None or _sulfur_block(e) == (plain("kTnt") if eats else None), (rule, eats, e.equipment)
        _sulfur_gone(a)


@test()
def a_spear_finds_a_sulfur_cube_that_is_lit(srv: Server):
    """SulfurCube.isInvulnerableToPiercingWeapon: "super.isInvulnerableToPiercingWeapon() && !isPrimed()" - what nothing hurts a stab goes
    past, but for one that is lit."""
    a = _sulfur_start(srv)
    x, y, z = SPAWN
    give(a, 36, I["kIronSpear"])
    hold(a, 0)
    look(a, 0.0, 20.6)
    for more, found in ((",fuse:80", True), ("", False)):
        _sulfur(a, (x, y, z + 3), "stone", f"Size:1,NoAI:1b,Tags:[ball],Invulnerable:1b{more}")
        settle(a, ticks=30)
        mark = len(a.sounds)
        a.send("player_action", varint(8) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))      # STAB
        settle(a)
        assert bool([s for s in a.sounds[mark:] if s[0] == mc.SOUND["kItemSpearHit"]]) == found, (more, a.sounds[mark:])
        _sulfur_gone(a)


@test()
def a_sulfur_cube_with_magma_burns_who_touches_it(srv: Server):
    """SulfurCube.applyContactDamage: a block of magma in it hurts whom it is pushed against, by nobody's doing, and a player who touches it,
    by its own - but not one whose boots walk on what is hot (#burn_from_stepping: frost walker)."""
    a = _sulfur_start(srv)
    x, y, z = SPAWN
    hot = mc.DAMAGE_TYPE["minecraft:sulfur_cube_hot"]
    for block, burns in (("magma_block", True), ("dirt", False)):
        _sulfur(a, (x + 5, y, z), block, "Size:1,Tags:[ball]")
        cow = _mob(a, "kCow", f"summon cow {x + 5.6} {y} {z} {{{NO_SPEED}}}")
        mark = len(a.damage_events)
        step_game(a, 3)
        hits = [hit[:4] for hit in a.damage_events[mark:] if hit[0] == cow.id]
        assert hits == ([(cow.id, hot, None, None)] if burns else []), (block, hits)
        assert _entity_tag(a, _by_uuid(cow), "Health") == ("9.0f" if burns else "10.0f"), block
        _sulfur_gone(a)

    # A cart takes it too, and is gone with the fifth hit or so - in the tick of who dealt it, which has the rest of that tick still: an
    # attribute that changed is looked at behind whom it pushes (LivingEntity.tick: refreshDirtyAttributes).
    run_command(a, "gamerule entity_drops false")
    last = 0
    for again in (False, True):
        cart = _mob(a, "kChestMinecart", f"summon chest_minecart {x + 5} {y} {z}")
        _mob(a, "kSulfurCube", f'summon sulfur_cube {x + 5} {y} {z} {{Size:1,NoAI:1b,Tags:[ball],equipment:{{body:{{id:"minecraft:magma_block"}}}}}}')
        if not again:
            last = _until(a, lambda: cart.id not in a.entities, 20)
            assert last is not None and last >= 4, last
        else:
            step_game(a, last - 1)
            assert cart.id in a.entities and _entity_tag(a, BALL, "Health") == "8.0f"
            run_command(a, f"attribute {BALL} minecraft:max_health base set 2")
            step_game(a, 1)
            settle(a)
            assert cart.id not in a.entities and _entity_tag(a, BALL, "Health") == "2.0f", (last, _entity_tag(a, BALL, "Health"))
        _sulfur_gone(a)

    change_mode(a, "gamemode survival")
    settle(a, ticks=70)     # (whoever has just come cannot be hurt for a while)
    cube = _sulfur(a, (x + 5, y, z), "magma_block", "Size:1,NoAI:1b,Tags:[ball]")
    for boots, burns in ((False, True), (True, False)):
        run_command(a, "effect give @s minecraft:instant_health 1 9")
        if boots:
            change_mode(a, "gamemode creative")
            give_stack(a, WORN_FEET, "kDiamondBoots", enchantments(frost_walker=2))
            settle(a)
            change_mode(a, "gamemode survival")
        settle(a, ticks=25)
        assert a.health == 20.0, a.health
        mark, told = len(a.damage_events), len(a.health_log)
        run_command(a, f"tp @s {x + 5} {y} {z - 1.1}")
        settle(a, ticks=6)
        run_command(a, f"tp @s {x} {y} {z}")
        hits = {hit[:4] for hit in a.damage_events[mark:]}
        assert hits == ({(a.entity_id, hot, cube.id, cube.id)} if burns else set()), (boots, hits)
        assert not burns or a.health_log[told][0] == 19.0, a.health_log[told:]


@test()
def what_is_in_a_sulfur_cube_floats_or_sinks(srv: Server):
    """SulfurCube.travelInFluid: with wool or planks in it (SulfurCubeArchetype.buoyant) it lies in the water with a third of a block or so under,
    and goes on bobbing; with stone or iron it lies on the ground. Neither drowns (canBreatheUnderwater), and no snow is cold to it
    (canFreeze) - where one with no block loses its breath and freezes."""
    a = _sulfur_start(srv)
    x, y, z = SPAWN
    bx, by, bz = int(x) + 3, int(y), int(z) - 2
    run_command(a, f"fill {bx - 1} {by} {bz - 1} {bx + 3} {by + 3} {bz + 3} glass")
    run_command(a, f"fill {bx} {by + 3} {bz} {bx + 2} {by + 3} {bz + 2} air")
    run_command(a, f"fill {bx} {by} {bz} {bx + 2} {by + 2} {bz + 2} water")
    for block, floats in (("white_wool", True), ("oak_planks", True), ("stone", False), ("iron_block", False)):
        _sulfur(a, (bx + 1.5, by + 1.0, bz + 1.5), block, "Size:1,Tags:[ball]")
        step_game(a, 200)
        highs = set()
        for _ in range(8):
            step_game(a, 2)
            highs.add(_lies(a, BALL)[1] - by)
        # (The water is three blocks deep, less the ninth its topmost lacks: 2.89. What bears one is what is deeper than a fifth of its height,
        # times 0.04; what draws it down in water, 0.005: so 0.32 of it are under - and a little more and less as it bobs.)
        if floats:
            assert len(highs) > 1 and all(2.4 < high < 2.75 for high in highs), (block, highs)
        else:
            assert all(abs(high) < 1e-6 for high in highs), (block, highs)
        kept = _entity_tag(a, BALL, "Air"), _entity_tag(a, BALL, "Health")
        assert kept == ("300s", "8.0f"), (block, kept)
        _sulfur_gone(a)
    _sulfur(a, (bx + 1.5, by, bz + 1.5), None, "Size:1,NoAI:1b,Tags:[ball]")
    step_game(a, 20)
    assert int(_entity_tag(a, BALL, "Air").rstrip("s")) < 300
    _sulfur_gone(a)
    run_command(a, f"fill {bx - 1} {by} {bz - 1} {bx + 3} {by + 3} {bz + 3} air")
    setblock(a, (bx, by, bz), "powder_snow")
    for block in ("stone", None):
        e = _sulfur(a, (bx + 0.5, by, bz + 0.5), block, "NoAI:1b,Tags:[ball]")
        step_game(a, 10)
        assert ("TicksFrozen" in _cube_tag(a, e)) == (block is None), block       # (nought is not written)
        _sulfur_gone(a)


@test()
def a_sulfur_cube_goes_to_a_block_and_takes_it(srv: Server):
    """SulfurCubeSearchForItemsGoal, pickUpItem: a grown one with nothing in it turns to a block that lies within eight blocks, hops there and
    takes one of the three - seen to -, a young one lets it lie; shorn it takes none for a hundred ticks. SulfurCubeTemptGoal: it comes to
    who holds one, a young one to a slime ball."""
    a = _sulfur_start(srv)
    x, y, z = SPAWN
    lies = f'summon item {x + 10} {y} {z} {{Item:{{id:"minecraft:stone",count:3}}}}'
    run_command(a, lies)
    (stone,) = items_of(a, "kStone")
    young = _sulfur(a, (x + 10, y, z + 0.4), None, f"Size:0,Age:-24000,{NO_SPEED}")
    step_game(a, 40)
    assert _sulfur_block(young) is None and stone.id in a.entities and "SulfurCubeSearchForItemsGoal" not in _running(a, young)
    _sulfur_gone(a)

    run_command(a, lies)
    (stone,) = items_of(a, "kStone")
    cube = _sulfur(a, (x + 4, y, z), None, "Size:1,Tags:[ball]")
    assert _until(a, lambda: "SulfurCubeSearchForItemsGoal" in _running(a, cube), 6) is not None, _running(a, cube)
    mark, heard = len(a.entity_log), len(a.sounds)
    assert _until(a, lambda: _sulfur_block(cube) == plain("kStone"), 900) is not None, (cube.pos, _running(a, cube))
    assert [e[2] for e in a.entity_log[mark:] if e[0] == "take_item_entity" and e[1] == stone.id] == [(cube.id, 1)], a.entity_log[mark:]
    assert len(_sulfur_heard(a, "kEntitySulfurCubeAbsorb", heard)) == 1 and _entity_tag(a, _by_uuid(stone), "Item.count") == "2"
    assert "body: 2.0f" in _entity_tag(a, BALL, "drop_chances")
    run_command(a, "kill @e[type=item]")
    step_game(a, 2)
    # (It lies up to ten blocks from her: she goes to it, shears it and goes back.)
    where = _lies(a, BALL)
    run_command(a, f"tp @s {where[0] - 2.5} {y} {where[2]}")
    _use_on(a, cube, I["kShears"])
    run_command(a, f"tp @s {x} {y} {z}")
    run_command(a, "clear @s")
    again = _until(a, lambda: _sulfur_block(cube) == plain("kStone"), 900)
    assert again is not None and again >= 100, again
    _sulfur_gone(a)

    for age, item, wanted in (("Size:1", "kDirt", True), ("Size:1", "kSlimeBall", False), ("Size:0,Age:-24000", "kSlimeBall", True),
                              ("Size:0,Age:-24000", "kDirt", False)):
        give(a, 36, I[item])
        hold(a, 0)
        cube = _sulfur(a, (x + 7, y, z), None, f"{age},Tags:[ball]")
        # (A cube's own way takes it somewhere else each two to five seconds: whether it is after her says the goal.)
        came = _until(a, lambda: "SulfurCubeTemptGoal" in _running(a, cube), 12)
        assert (came is not None) == wanted, (age, item, _running(a, cube))
        if wanted:
            assert _until(a, lambda: math.dist(_lies(a, BALL)[::2], (x, z)) < 1.3, 900) is not None, (age, item, _lies(a, BALL))
        _sulfur_gone(a)


@test()
def a_lead_holds_a_sulfur_cube_that_has_a_block(srv: Server):
    """SulfurCube.canBeLeashed: "hasBodyItem()"."""
    a = _sulfur_start(srv)
    x, y, z = SPAWN
    for block in (None, "dirt"):
        e = _sulfur(a, (x + 2, y, z), block, "Size:1,NoAI:1b,Tags:[ball]")
        _use_on(a, e, I["kLead"])
        step_game(a, 1)
        settle(a)
        assert e.leash_holder == (a.entity_id if block else 0), (block, e.leash_holder)
        _sulfur_gone(a)

    # One that has been led about lies as still as before when it is let go: its navigation told it where to go, and it does nothing about
    # that (SulfurCubeMobMoveControl). By the server's own account, a line in a hundred of its ticks: nobody is told who rests.
    e = _sulfur(a, (x + 3, y, z), "stone", "Size:1,Tags:[ball]")

    def wakes() -> int:
        """How many are not at rest, after a while."""
        step_game(a, 100)
        lines = len(tick_stats(srv))
        for _ in range(2000):
            if len(told := tick_stats(srv)) > lines + 1:
                return int(told[-1][7]) - int(told[-1][8])
            settle(a, ticks=1)
        raise AssertionError("no account of its ticks")
    before = wakes()
    _use_on(a, e, I["kLead"])
    run_command(a, f"tp @s {x - 6} {y} {z}")
    was = _lies(a, BALL)
    step_game(a, 60)
    assert _lies(a, BALL)[0] < was[0] - 1.0, (was, _lies(a, BALL))
    run_command(a, "clear @s")
    run_command(a, "kill @e[type=item]")
    run_command(a, f"tp @s {_lies(a, BALL)[0] - 2.5} {y} {z}")
    _use_on(a, e, None)
    settle(a)
    assert e.leash_holder == 0, e.leash_holder
    run_command(a, "kill @e[type=item]")
    assert wakes() == before, (before, tick_stats(srv)[-1])


def _sulfur_told(a: Client, asked) -> tuple:
    """What a tag, and an attribute that hangs on its block, say of the ball: by `asked`, a function of a command's tail."""
    tag = lambda path: shown(asked(f"data get entity {BALL} {path}")["with"][-1])        # noqa: E731
    return (*(tag(path) for path in ("Size", "Age", "Health", "fuse", "pickup_timer", "from_bucket", "equipment.body.id")),
            float(asked(f"attribute {BALL} minecraft:bounciness get")["with"][-1]))


@test(chunk_unload_seconds=1)
def a_sulfur_cube_is_kept_with_what_is_in_it(srv: Server):
    """SulfurCube.addAdditionalSaveData: away with its chunk and back it is as large, as old and as hurt as it was, with the block in it, what
    that makes of it, and its fuse - which is shown as if it had just been lit (readAdditionalSaveData: MAX_FUSE). It stays, however far
    everybody is (requiresCustomPersistence)."""
    a = srv.client()
    ja = join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    line = (f'summon sulfur_cube 18.5 {SPAWN[1]} 0.5 {{Size:1,NoAI:1b,Tags:[ball],Health:5f,fuse:90,pickup_timer:7,from_bucket:1b,'
            'equipment:{body:{id:"minecraft:stone"}}}')
    e = _mob(a, "kSulfurCube", line)
    step_game(a, 10)
    asked = lambda what: said_one(a, what)      # noqa: E731
    before = _sulfur_told(a, asked)
    assert before == ("1", "0", "5.0f", "80", "7", "1b", '"minecraft:stone"', 0.6000000238418579) and _sulfur_fuse(e) == 90, (before, e.data)
    walk_to_chunk(a, ja, 16 * 40 + 8.5, 8.5, 2)
    nobody = [failure(tr("argument.entity.notfound.entity"))]
    for _ in range(1000):
        if reaches(a, "data get entity @e[type=sulfur_cube,limit=1] UUID") == nobody:
            break
    else:
        raise AssertionError("its chunk is there still")
    walk_to_chunk(a, ja, 8.5, 8.5, 2)
    pass_ticks((a,), lambda _: len(of_type(a, "kSulfurCube")) == 1)
    settle(a)
    (back,) = of_type(a, "kSulfurCube").values()
    assert _sulfur_told(a, asked) == before and _sulfur_fuse(back) == 80 and _sulfur_block(back) == plain("kStone"), (back.data, back.equipment)
    assert _size_shown(back) == 2


@test()
def a_sulfur_cube_crosses_with_what_is_in_it(srv: Server):
    """One that is lit and sent to the nether is there what it was - its block, its fuse, its size - and burns down there."""
    a, b = _sulfur_start(srv), srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    b.order, mark = [], len(a.chat)
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
    crossed(b, said=False)
    pass_ticks((a, b), lambda _: a.said(mark))
    x, y, z = SPAWN
    e = _sulfur(a, (x + 3, y, z), "tnt", "Size:1,NoAI:1b,NoGravity:1b,Tags:[ball]")
    _use_on(a, e, I["kFlintAndSteel"])
    # (With somebody in the nether every dimension is asked who the ball is: the answer comes some loops later.)
    before = _sulfur_told(a, lambda what: reaches(a, what, (b,))[0])
    assert before[0] == "1" and before[3] == "120" and before[6] == '"minecraft:tnt"', before
    reaches(a, f"execute in minecraft:the_nether run tp {BALL} 10.5 90 8.5", (b,))
    pass_ticks((a, b), lambda _: of_type(b, "kSulfurCube") and e.id not in a.entities)
    settle(a, b)
    (there,) = of_type(b, "kSulfurCube").values()
    assert not of_type(a, "kSulfurCube") and _size_shown(there) == 2 and _sulfur_block(there) == plain("kTnt"), (there.data, there.equipment)
    now = _sulfur_told(a, lambda what: reaches(a, f"execute in minecraft:the_nether run {what}", (b,))[0])
    assert now == before, (now, before)
    # (Both games stand still, and step together.)
    step_game(a, 121)
    pass_ticks((a, b), lambda _: b.explosions)
    assert there.id not in b.entities and b.explosions[0]["radius"] == 3.0, b.explosions
