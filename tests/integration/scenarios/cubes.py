# SPDX-License-Identifier: GPL-3.0-or-later
# The slime and the magma cube (src/server/mobs/mob_cubes.cpp): how large one is and what goes by that, how it hops, whom it hurts,
# what it leaves of itself. (A sulfur cube's are in sulfur_cube.py; that a frog eats the smallest, a_frog_catches_a_slime in run.py.)

CUBE_SIZE = mc._constants("entities.hpp", "abstract_cube_mob")["kIdSize"]
CUBES = (("kSlime", "slime"), ("kMagmaCube", "magma_cube"))


def _cube(a: Client, name: str, at: tuple, more: str = ""):
    """A slime or a magma cube of a tag (which nothing is drawn for): `more` is what it says."""
    kind = {"slime": "kSlime", "magma_cube": "kMagmaCube"}[name]
    return _mob(a, kind, f"summon {name} {at[0]} {at[1]} {at[2]} {{{more}}}")


def _size_shown(e) -> int:
    return e.data.get(CUBE_SIZE, (0, 1))[1]


def _cubes_gone(a: Client) -> None:
    """None is there any more, nor anything else that is no player - where none comes by itself meanwhile. (One that is killed leaves
    others behind, unless it is the smallest: peace just takes it - Mob.checkDespawn discards.)"""
    run_command(a, "difficulty peaceful")
    step_game(a, 1)
    run_command(a, "difficulty normal")
    run_command(a, "kill @e[type=!player]")
    step_game(a, 21)
    run_command(a, "kill @e[type=!player]")
    settle(a)
    assert not of_type(a, "kSlime") and not of_type(a, "kMagmaCube"), a.entities


def _cube_heard(a: Client, ticks: int, jump: str, squish: str, tag: str | None = None) -> tuple[list, list, list]:
    """Of so many ticks those in which a cube was heard to jump, and to come down behind that: (tick, source, volume, pitch). And, of
    one with a tag, where it was at the end of each. (The first time it is heard to come down is where it was put, and its first
    jump is due at once.)"""
    up, down, been = [], [], []
    for tick in range(ticks):
        mark = len(a.sounds)
        step_game(a, 1)
        for sound, source, _, volume, pitch in a.sounds[mark:]:
            if sound in (mc.SOUND[jump], mc.SOUND[squish]):
                (up if sound == mc.SOUND[jump] else down).append((tick, source, volume, pitch))
        if tag:
            been.append(_lies(a, f"@e[tag={tag},limit=1]"))
    return up, [landed for landed in down if up and landed[0] > up[0][0]], been


def _cube_tag(a: Client, e) -> str:
    """All that an operator is told of one."""
    said = said_one(a, f"data get entity {_by_uuid(e)}")
    assert said["translate"] == "commands.data.entity.query", said
    return shown(said["with"][-1])


def _cube_waits(up: list, down: list) -> list:
    """How many ticks it stood where it had come down, each time, until it was heard to jump again."""
    return [min(u[0] for u in up if u[0] > d[0]) - d[0] for d in down if any(u[0] > d[0] for u in up)]


def _slime_chunk(seed: int, cx: int, cz: int) -> bool:
    """WorldgenRandom.seedSlimeChunk(x, z, seed, 987234911), and "nextInt(10) == 0" of it: java.util.Random, and products that are
    ints but one. (Of the 2^31 it draws from the last eight are drawn again: never mind.)"""
    i32 = lambda v: (v + 2 ** 31) % 2 ** 32 - 2 ** 31       # noqa: E731
    mixed = seed + i32(i32(cx * cx) * 4987142) + i32(cx * 5947611) + i32(cz * cz) * 4392871 + i32(cz * 389711)
    state = (mixed ^ 987234911 ^ 0x5DEECE66D) & (2 ** 48 - 1)
    return ((state * 0x5DEECE66D + 11) & (2 ** 48 - 1)) // 2 ** 17 % 10 == 0


@test()
def cubes_are_as_large_as_their_tag_says(srv: Server):
    """AbstractCubeMob.setSize, of a tag's `Size` and one more - a Java int, held to 1 .. 127 -: whoever sees it is told, what looks
    for it by its box finds it as far as that reaches - but looks only through the sections that are two blocks about its own box, so
    the edge of the largest nobody finds (EntitySectionStorage) -, and its health, its speed and its blow go by it; and a magma cube's
    armour by the number it was given, before that was held to anything."""
    a = monster_start(srv)
    x, y, z = SPAWN
    # (max_health is 1024 at the most: its base may be more.)
    rows = [("", 1, 1), ("Size:0", 1, 1), ("Size:1", 2, 2), ("Size:3", 4, 4), ("Size:19", 20, 20), ("Size:126", 127, 127), ("Size:127", 127, 128),
            ("Size:-9", 1, -8), ("Size:2147483647", 1, -2147483648), ('Size:"3"', 1, 1), ("Size:2.9d", 3, 3)]
    for kind, name in CUBES:
        for i, (said, size, given) in enumerate(rows):
            tag = f"{name}{i}"
            e = _cube(a, name, (x + 4, y + 30, z), f"NoAI:1b,Tags:[{tag}]{',' if said else ''}{said}")
            one = f"@e[tag={tag},limit=1]"
            assert _size_shown(e) == size, (name, said, e.data)
            assert _entity_tag(a, one, "Size") == str(size - 1), (name, said)
            assert _entity_tag(a, one, "Health") == f"{float(min(size * size, 1024))}f", (name, said)
            assert _attribute(a, [e], "max_health base get") == [size * size], (name, said)
            assert _attribute(a, [e], "movement_speed base get") == [f32(f32(0.2) + f32(f32(0.1) * size))], (name, said)
            assert _attribute(a, [e], "attack_damage base get") == [size], (name, said)
            armor = (given * 3 + 2 ** 31) % 2 ** 32 - 2 ** 31 if name == "magma_cube" else 0
            assert _attribute(a, [e], "armor base get") == [armor], (name, said)
            half = 0.26 * size
            for off in (half - 0.1, half + 0.1, 5.0):       # (a selector's box is a block wide: from there on)
                found = off < half and x + 4 + off - 2.0 < 16.0         # (its middle is in the first section)
                got = said_one(a, f"data get entity @e[tag={tag},x={x + 4 + off:.4f},y={y + 30.1:.4f},z={z},dx=0,dy=0,dz=0,limit=1] Size")
                assert (got != failure(tr("argument.entity.notfound.entity"))) == found, (name, said, off, got)
            _cubes_gone(a)


@test()
def cubes_come_in_three_sizes(srv: Server):
    """setSpawnSize: "1 << sizeScale" of a draw in three - which half the special multiplier may raise: nought in a new world -, so of
    sixty that a command makes with no tag some are of size one, some of two, some of four and none of another, each with all the
    health of its size. (None of forty is a chance in ten million.) None is young, whatever else is drawn of a group."""
    a = monster_start(srv)
    x, y, z = SPAWN
    for kind, name in CUBES:
        said = _ask_all(a, [f"summon {name} {x + 3 + i % 8 * 3} {y} {z - 12 + i // 8 * 3}" for i in range(60)])
        assert all(m["translate"] == "commands.summon.success" for m in said), said
        settle(a)
        made = list(of_type(a, kind).values())
        sizes = [_size_shown(e) for e in made]
        assert len(made) == 60 and set(sizes) == {1, 2, 4}, sizes
        assert _attribute(a, made, "max_health get") == [size * size for size in sizes]
        assert all(mc.AGEABLE_DATA["kBaby"] not in e.data for e in made)
        _cubes_gone(a)


@test(chunk_unload_seconds=1)
def cubes_are_kept_with_all_that_is_theirs(srv: Server):
    """What a command made of one is over what its size makes of it (readAdditionalSaveData reads the size first, and the attributes
    and the health behind it): away with its chunk and back, a slime of size four that was slowed down and hurt is as large, as slow
    and as hurt as it was - one, for neither its leaving nor its coming is a death."""
    a = srv.client()
    ja = join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    _cube(a, "slime", (18.5, SPAWN[1], 0.5), "Size:3,NoAI:1b,Tags:[kept]")
    _cube(a, "magma_cube", (24.5, SPAWN[1], 0.5), "Size:1,NoAI:1b,Tags:[hot]")
    run_command(a, "attribute @e[tag=kept,limit=1] minecraft:movement_speed base set 0.125")
    run_command(a, "attribute @e[tag=kept,limit=1] minecraft:max_health base set 40")
    run_command(a, "damage @e[tag=kept,limit=1] 5")
    run_command(a, "attribute @e[tag=hot,limit=1] minecraft:armor base set 1.5")
    told = lambda: [(_entity_tag(a, f"@e[tag={tag},limit=1]", "Size"), _entity_tag(a, f"@e[tag={tag},limit=1]", "Health"),      # noqa: E731
                     *(float(said_one(a, f"attribute @e[tag={tag},limit=1] minecraft:{name} base get")["with"][-1])
                       for name in ("movement_speed", "max_health", "attack_damage", "armor"))) for tag in ("kept", "hot")]
    before = told()
    assert before == [("3", "11.0f", 0.125, 40.0, 4.0, 0.0), ("1", "4.0f", f32(f32(0.2) + f32(f32(0.1) * 2)), 4.0, 2.0, 1.5)], before
    walk_to_chunk(a, ja, 16 * 40 + 8.5, 8.5, 2)
    nobody = [failure(tr("argument.entity.notfound.entity"))]
    for _ in range(1000):
        if reaches(a, "data get entity @e[type=slime,limit=1] UUID") == nobody:
            break
    else:
        raise AssertionError("its chunk is there still")
    walk_to_chunk(a, ja, 8.5, 8.5, 2)
    pass_ticks((a,), lambda _: len(of_type(a, "kSlime")) == 1 and len(of_type(a, "kMagmaCube")) == 1)
    assert told() == before, told()
    assert [_size_shown(e) for kind in ("kSlime", "kMagmaCube") for e in of_type(a, kind).values()] == [4, 2]


@test()
def cubes_hop(srv: Server):
    """CubeMobMoveControl: a cube stands where it came down until its jump is due - ten to twenty-nine of the ticks its goals are
    looked at, which is every other one: 21 to 60 ticks -, a magma cube four times as long: 81 to 234. It is heard to jump and to
    come down, as loud as it is large, and it gets about by nothing else."""
    a = monster_start(srv)
    run_command(a, "tick rate 1000")        # (its ticks are counted, one step at a time)
    x, y, z = SPAWN
    hostile = 5     # (SoundSource.HOSTILE)
    for name, size, jump, squish, waits, higher, ticks in (
            ("slime", 1, "kEntitySlimeJumpSmall", "kEntitySlimeSquishSmall", (21, 60), 1.4, 260),
            ("slime", 2, "kEntitySlimeJump", "kEntitySlimeSquish", (21, 60), 0.8, 260),
            ("magma_cube", 1, "kEntityMagmaCubeJump", "kEntityMagmaCubeSquishSmall", (81, 234), 1.4, 560)):
        _cube(a, name, (x + 4, y, z), f"Size:{size - 1},Tags:[hops]")
        up, down, been = _cube_heard(a, ticks, jump, squish, "hops")
        assert len(up) >= 3 and len(down) >= 2, (name, size, up, down)
        assert all(source == hostile and volume == f32(f32(0.4) * size) for _, source, volume, _ in up + down), (up, down)
        # getSoundPitch: "((nextFloat() - nextFloat()) * 0.2f + 1.0f) * (isTiny() ? 1.4f : 0.8f)", and, as it lands, "/ 0.8f".
        assert all(0.8 * higher - 1e-5 <= pitch <= 1.2 * higher + 1e-5 for *_, pitch in up), up
        assert all(1.0 - 1e-5 <= pitch <= 1.5 + 1e-5 for *_, pitch in down), down
        waited = _cube_waits(up, down)
        assert waited and all(waits[0] <= wait <= waits[1] for wait in waited), (name, size, waited, up, down)
        # Once it has come to rest behind a hop - it slides, by less than half of what it did the tick before - it stands until the
        # next; and each hop has taken it somewhere else.
        spots = []
        for (landed, *_), wait in zip(down, waited):
            assert been[landed + 10] == been[landed + wait - 1] and been[landed + 10][1] == y, (landed, wait, been[landed:landed + wait])
            assert been[landed + wait][1] > y + 0.4, (landed, wait, been[landed + wait])
            spots.append(been[landed + 10])
        assert all(math.dist(p, q) > 0.05 for p, q in zip([(x + 4, y, z), *spots], spots)), spots
        _cubes_gone(a)


def _cube_apex(power: float) -> float:
    """How high one gets that starts upwards at that speed: "(movement.y - gravity) * 0.98f" a tick."""
    top = at = 0.0
    speed = power
    for _ in range(60):
        at += speed
        top = max(top, at)
        speed = (speed - 0.08) * 0.9800000190734863
    return top


@test()
def cubes_jump_as_high_as_their_kind_does(srv: Server):
    """AbstractCubeMob.jumpFromGround: as fast as any mob (0.42) - and a magma cube by a tenth more for each of its size
    (MagmaCube.jumpFromGround). A cube jumps first as soon as it stands."""
    a = monster_start(srv)
    run_command(a, "tick rate 1000")
    x, y, z = SPAWN
    for name, sizes in (("slime", (1, 2, 4)), ("magma_cube", (1, 2, 4))):
        for size in sizes:
            _cube(a, name, (x + 6, y, z), f"Size:{size - 1},{NO_SPEED},Tags:[jumps]")
            high = 0.0
            for _ in range(24):
                step_game(a, 1)
                high = max(high, _lies(a, "@e[tag=jumps,limit=1]")[1] - y)
            power = f32(f32(0.42) + f32(f32(0.1) * size)) if name == "magma_cube" else f32(0.42)
            assert abs(high - _cube_apex(power)) < 1e-9, (name, size, high, _cube_apex(power))
            _cubes_gone(a)


@test()
def cubes_are_after_who_is_near_their_height(srv: Server):
    """NearestAttackableTargetGoal's selector: a player no more than four blocks over it is a target (Slime.addTargetingGoals) - and
    whoever a cube is after it hops towards, a third of the ticks between two hops, if it can hurt them (CubeMobAttackGoal, of one that
    is not the smallest). A player further up is nobody to it."""
    a = monster_start(srv)
    run_command(a, "tick rate 1000")
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    # (One without a speed hops where it is, a block and a quarter high: from seven blocks up nobody is ever within four of it.)
    setblock(a, (int(x), int(y) + 6, int(z)), "stone")
    for off, near in ((7, False), (0, True)):
        run_command(a, f"tp @s {x} {y + off} {z}")
        _cube(a, "slime", (x, y, z + 6), f"Size:1,{NO_SPEED}")
        up, down, _ = _cube_heard(a, 400, "kEntitySlimeJump", "kEntitySlimeSquish")
        waited = _cube_waits(up, down)
        # (jumpDelay / 3: 3 .. 9 of the ticks its goals are looked at - 7 to 20 ticks.)
        fast = [wait for wait in waited if wait <= 20]
        assert bool(fast) == near and all(7 <= wait <= 60 for wait in waited), (off, waited)
        if near:
            assert len(fast) >= 3, waited
        _cubes_gone(a)


@test()
def cubes_hurt_whom_they_touch(srv: Server):
    """dealDamage: whom a cube touches it hurts by its blow - by its size, a magma cube two more -, as often as they may be hurt; the
    smallest slime hurts nobody, a cube without an AI neither. A player in survival is hurt by one that stands beside them, and heard to
    be hit. (And in a game that stands still, too: who plays ticks on, and touches what is there. So nobody counts those ticks here,
    and she has the health for any number of them.)"""
    a = monster_start(srv)
    run_command(a, "tick rate 1000")
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    step_game(a, 60)        # (whoever has just come cannot be hurt for a while)
    run_command(a, "gamerule natural_health_regeneration false")
    run_command(a, "attribute @s minecraft:max_health base set 1000")
    for name, size, more, hurts in (("slime", 4, "", 4.0), ("slime", 2, "", 2.0), ("slime", 1, "", None), ("magma_cube", 1, "", 3.0),
                                    ("magma_cube", 2, "", 4.0), ("slime", 4, "NoAI:1b,", None)):
        run_command(a, "effect give @s minecraft:instant_health 1 9")
        step_game(a, 21)
        assert a.health == 1000.0, a.health
        mark, heard = len(a.damage_events), len(a.sounds)
        # Close enough that the box of the one meets the box of the other, a block wider: not so near that it hops onto them.
        e = _cube(a, name, (x + 0.3 + 0.26 * size + 0.4, y, z), f"{more}Size:{size - 1},{NO_SPEED}")
        step_game(a, 31)
        _cubes_gone(a)      # (what the last hit took is told a tick behind it)
        hits = a.damage_events[mark:]
        if hurts is None:
            assert not hits and a.health == 1000.0, (name, size, more, hits, a.health)
        else:
            mob_attack = mc.DAMAGE_TYPE["minecraft:mob_attack"]
            assert all(hit[:4] == (a.entity_id, mob_attack, e.id, e.id) for hit in hits), hits
            # (DAMAGE_COOLDOWN 20: again as soon as half of it is over - a hit in ten ticks.)
            assert len(hits) >= 3 and a.health == 1000.0 - len(hits) * hurts, (name, size, hits, a.health)
            attack = [s for s in a.sounds[heard:] if s[0] == mc.SOUND["kEntitySlimeAttack"]]
            assert len(attack) == len(hits) and all(s[3] == 1.0 and 0.8 <= s[4] <= 1.2 for s in attack), attack


@test()
def cubes_hurt_a_golem_that_walks_into_them(srv: Server):
    """AbstractCubeMob.push: an iron golem that is within a cube's reach is hurt by it each time it pushes it - where a cow in the
    same place, and anything else, is not."""
    a = monster_start(srv)
    run_command(a, "tick rate 1000")
    x, y, z = SPAWN
    for kind, name in (("kIronGolem", "iron_golem"), ("kCow", "cow")):
        other = _mob(a, kind, f"summon {name} {x + 6} {y} {z} {{{NO_SPEED}}}")
        cube = _cube(a, "slime", (x + 6.5, y, z), 'Size:3,attributes:[{id:"minecraft:movement_speed",base:0d},'
                                                  '{id:"minecraft:max_health",base:500d}],Health:500f')
        mark = len(a.damage_events)
        step_game(a, 8)
        hits = [hit for hit in a.damage_events[mark:] if hit[0] == other.id]
        if name == "iron_golem":
            assert hits and hits[0][:4] == (other.id, mc.DAMAGE_TYPE["minecraft:mob_attack"], cube.id, cube.id), hits
        else:
            assert not hits, hits
        _cubes_gone(a)


@test()
def cubes_leave_smaller_ones_behind(srv: Server):
    """AbstractCubeMob.remove: a cube that dies and is not the smallest is two to four of half its size when its death is over - a
    quarter of its width to each side of where it was, half a block up, with its name, its tags, its effects and no more weight than
    it had (ConversionType.SPLIT_ON_DEATH) and all the health of their size; the smallest leaves none. And what it is worth is its
    size, and what it leaves is the smallest's alone."""
    a = monster_start(srv)
    x, y, z = SPAWN
    e = _cube(a, "slime", (x + 6, y, z), 'Size:3,NoAI:1b,NoGravity:1b,CustomName:"Blob",Tags:[big],active_effects:[{id:"minecraft:speed",'
                                         'duration:9000,amplifier:1b}],Passengers:[{id:"minecraft:chicken",NoAI:1b}]')
    chicken = next(iter(of_type(a, "kChicken").values()))
    run_command(a, "damage @e[tag=big,limit=1] 100 minecraft:player_attack by @s")
    settle(a)
    assert sum(orb.data[mc.ORB_DATA["kValue"]][1] for orb in of_type(a, "kExperienceOrb").values()) == 4, of_type(a, "kExperienceOrb")
    step_game(a, 19)
    assert list(of_type(a, "kSlime")) == [e.id], of_type(a, "kSlime")
    marks = len(a.entity_log)
    step_game(a, 1)
    assert e.id not in a.entities
    assert ("entity_event", e.id, 60) in a.entity_log[marks:]      # (EntityEvent.POOF)
    parts = list(of_type(a, "kSlime").values())
    assert 2 <= len(parts) <= 4, parts
    # (Width / 2 is 1.04, and half of that to either side: west and east of the north first, then of the south.)
    where = sorted(part.spawned[0] for part in parts)
    due = sorted((x + 6 + ((i % 2) - 0.5) * 1.04, y + 0.5, z + ((i // 2) - 0.5) * 1.04) for i in range(len(parts)))
    assert all(math.dist(p, q) < 1e-6 for p, q in zip(where, due)), (where, due)
    for part in parts:
        assert _size_shown(part) == 2, part.data
        tag = _cube_tag(a, part)
        assert all(said in tag for said in ('CustomName: "Blob"', '"big"', '"minecraft:speed"', "Health: 4.0f", "NoGravity: 1b")), tag
    # (Its rider was put down, and is there still; and it left no slime ball.)
    assert chicken.id in a.entities and chicken.id not in {i for p in parts for i in p.passengers}, chicken
    assert not of_type(a, "kItem"), of_type(a, "kItem")
    _cubes_gone(a)

    # Of size two, thirty of them: two, three or four of size one come of each - all three numbers, or it is a chance in 60 000.
    for i in range(30):
        run_command(a, f"summon slime {x + 4 + i % 6 * 4} {y} {z - 10 + i // 6 * 4} {{Size:1,NoAI:1b}}", ticks=1)
    settle(a)
    run_command(a, "kill @e[type=slime]")
    step_game(a, 21)
    came = [part.spawned[0] for part in of_type(a, "kSlime").values()]
    counts = [sum(abs(p[0] - (x + 4 + i % 6 * 4)) < 1 and abs(p[2] - (z - 10 + i // 6 * 4)) < 1 for p in came) for i in range(30)]
    assert set(counts) == {2, 3, 4} and sum(counts) == len(came), counts
    assert all(_size_shown(part) == 1 for part in of_type(a, "kSlime").values())
    run_command(a, "kill @e[type=slime]")
    step_game(a, 21)
    assert not of_type(a, "kSlime")

    # Each of them turns its own way while it falls (CubeMobMoveControl is made with a direction, all round), a quarter a tick.
    _ask_all(a, [f"summon slime {x + 4 + i % 6 * 4} {y} {z - 10 + i // 6 * 4} {{Size:1}}" for i in range(12)])
    run_command(a, "kill @e[type=slime]")
    step_game(a, 23)
    settle(a)
    parts = list(of_type(a, "kSlime").values())
    ways = [shown(said["with"][-1]) for said in _ask_all(a, [f"data get entity {_by_uuid(part)} Rotation[0]" for part in parts])]
    assert len(parts) >= 24 and len({round(float(way.rstrip("f"))) for way in ways}) > len(parts) // 2, ways
    _cubes_gone(a)

    # Not in peace, where there is none to be made; and one that is taken away while it lives leaves none either.
    _cube(a, "slime", (x + 6, y, z), "Size:3,NoAI:1b")
    run_command(a, "kill @e[type=slime]")
    step_game(a, 10)
    run_command(a, "difficulty peaceful")
    step_game(a, 2)
    assert not of_type(a, "kSlime")


@test()
def cubes_come_of_who_oozes(srv: Server):
    """OozingMobEffect: who dies with it leaves two slimes of size two, half a block up - but no more than there is room for beside
    the slimes within two blocks of it, of which there may be twenty-four with them."""
    a = monster_start(srv)
    x, y, z = SPAWN
    for about, came in ((0, 2), (22, 2), (23, 1), (24, 0)):
        for i in range(about):      # (they stand where they are put, and are pushed by nobody: a block and a half off)
            run_command(a, f"summon slime {x + 6} {y} {z + 1.6} {{Size:0,NoAI:1b,Tags:[about]}}", ticks=1)
        _mob(a, "kPig", f'summon pig {x + 6} {y} {z} {{NoAI:1b,Tags:[oozes],active_effects:[{{id:"minecraft:oozing",duration:9000}}]}}')
        known = set(of_type(a, "kSlime"))
        run_command(a, "kill @e[type=pig]")
        step_game(a, 20)
        new = [e for eid, e in of_type(a, "kSlime").items() if eid not in known]
        assert len(new) == came, (about, new)
        for e in new:
            assert _size_shown(e) == 2 and all(abs(p - q) < 1e-6 for p, q in zip(e.spawned[0], (x + 6, y + 0.5, z))), e.spawned
            assert _entity_tag(a, _by_uuid(e), "Health") == "4.0f"
        _cubes_gone(a)


@test()
def cubes_carry_who_sits_on_them_higher_the_larger_they_are(srv: Server):
    """getPassengerAttachmentPoint: "dimensions.height() - 0.015625 * getSize() * scale" over it - and the scale is that of its age, a half
    for a young one, of which there is none but a sulfur cube."""
    a = monster_start(srv)
    x, y, z = SPAWN
    high = {}
    for size in (1, 2, 4):
        run_command(a, f"summon slime {x + 4} {y} {z} {{NoAI:1b,Size:{size - 1},Passengers:[{_one('chicken')}]}}")
        step_game(a, 1)
        high[size] = _lies(a, "@e[type=chicken,limit=1]")[1] - y
        run_command(a, "kill @e[type=chicken]")
        _cubes_gone(a)
    for size in (2, 4):
        assert abs((high[size] - high[1]) - ((0.52 - 0.015625) * (size - 1))) < 1e-6, high
    for age in (0, -24000):
        run_command(a, f"summon sulfur_cube {x + 4} {y} {z} {{NoAI:1b,Size:0,Age:{age},Passengers:[{_one('chicken')}]}}")
        step_game(a, 1)
        high[age] = _lies(a, "@e[type=chicken,limit=1]")[1] - y
        run_command(a, "kill @e[type=!player]")
        step_game(a, 21)
    assert abs(high[-24000] - high[0] - 0.015625 / 2) < 1e-9, high


@test()
def cubes_of_magma_do_not_burn(srv: Server):
    """MagmaCube.isOnFire: "return false" - one that a tag says has fire on it is not shown to burn, where a slime is. A slime dies in
    lava, a magma cube does not."""
    a = monster_start(srv)
    x, y, z = SPAWN
    for name, burns in (("slime", True), ("magma_cube", False)):
        e = _cube(a, name, (x + 4, y, z), "NoAI:1b,Size:3,Fire:200s")
        step_game(a, 2)
        assert bool(e.data.get(D_FLAGS, (0, 0))[1] & 1) == burns, (name, e.data)
        _cubes_gone(a)
    for dx in range(4):
        for dz in range(4):
            setblock(a, (int(x) + 3 + dx, int(y) - 1, int(z) + dz), "lava")
    _cube(a, "slime", (x + 5, y - 1, z + 2), "NoAI:1b,Size:1")
    _cube(a, "magma_cube", (x + 5, y - 1, z + 2), "NoAI:1b,Size:1,Tags:[bathes]")
    step_game(a, 60)
    assert not of_type(a, "kSlime") and _entity_tag(a, "@e[tag=bathes,limit=1]", "Health") == "4.0f"


@test()
def cubes_cross_to_another_dimension_whole(srv: Server):
    """One that a command sends to the nether is there what it was here - as large, as slow as it was made, as hurt - and none of it is
    left behind: that it goes is no death of it (setRemoved, which is not `remove`)."""
    a, b = monster_start(srv), srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    b.order, mark = [], len(a.chat)
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
    crossed(b, said=False)
    pass_ticks((a, b), lambda _: a.said(mark))
    x, y, z = SPAWN
    e = _cube(a, "slime", (x + 4, y, z), "Size:3,NoAI:1b,Tags:[goes]")
    run_command(a, "attribute @e[tag=goes,limit=1] minecraft:movement_speed base set 0.125")
    run_command(a, "damage @e[tag=goes,limit=1] 5")
    settle(a, b)
    reaches(a, "execute in minecraft:the_nether run tp @e[tag=goes] 10.5 70 8.5", (b,))
    pass_ticks((a, b), lambda _: of_type(b, "kSlime") and e.id not in a.entities)
    settle(a, b)
    (there,) = of_type(b, "kSlime").values()
    assert _size_shown(there) == 4 and not of_type(a, "kSlime"), (there.data, of_type(a, "kSlime"))
    asked = lambda what: reaches(a, f"execute in minecraft:the_nether run {what}", (b,))[0]["with"][-1]        # noqa: E731
    assert shown(asked("data get entity @e[tag=goes,limit=1] Size")) == "3"
    assert shown(asked("data get entity @e[tag=goes,limit=1] Health")) == "11.0f"
    assert float(asked("attribute @e[tag=goes,limit=1] minecraft:movement_speed base get")) == 0.125
    assert float(asked("attribute @e[tag=goes,limit=1] minecraft:attack_damage base get")) == 4.0


@test()
def slimes_come_in_a_swamp_by_the_moon():
    """Slime.checkSlimeSpawnRules: in a swamp (#allows_surface_slime_spawns) one may come in any chunk, over the height of 50 and under 70,
    as often as the moon is full (surface_slime_spawn_chance: every other time by a full one, never by a new one). So, over nothing else,
    four floors of a quarter of the land each, where feet are at 50, 51, 69 and 70: slimes come to the middle two, other monsters to all."""
    world = tempfile.mkdtemp(prefix="world-swamp-")
    srv = None
    try:
        def opened(**settings) -> Client:
            nonlocal srv
            srv = Server(EXE, world=world, difficulty="normal", view_distance=4, **settings)
            c = srv.client()
            join(c, "Alice", view=4)
            c.send("player_loaded")
            settle(c)
            make_op(srv, c, "Alice")
            assert run_command(c, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
            return c

        a = opened()
        for y in range(-64, -60):
            assert run_command(a, f"fill -64 {y} -64 79 {y} 79 air")["said"] == [tr("commands.fill.success", 144 * 144)]
        floors = {(0, 0): 50, (1, 0): 51, (0, 1): 69, (1, 1): 70}
        for (east, south), feet in floors.items():
            x0, z0 = -64 + 72 * east, -64 + 72 * south
            said = run_command(a, f"fill {x0} {feet - 1} {z0} {x0 + 71} {feet - 1} {z0 + 71} stone")["said"]
            assert said == [tr("commands.fill.success", 72 * 72)], said
        # (And a wall along the edge of the third: a slime that hops off it dies of the fall, and is two to four of them on the first.)
        said = run_command(a, "fill -64 69 8 7 71 8 barrier")["said"]
        assert said == [tr("commands.fill.success", 72 * 3)], said
        run_command(a, "tp @s 8.5 60 8.5")
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
        for cx in range(-4, 5):
            for cz in range(-4, 5):
                rewrite_chunk(world, cx, cz, _in_biome("swamp"))

        a = opened(spawn_mobs="true")
        run_command(a, "tick rate 1000")
        for night, moon in ((0, "full"), (4, "new")):
            run_command(a, f"time set {night * 24000 + 18000}")
            run_command(a, "gamerule spawn_mobs true")
            run_command(a, "difficulty hard")       # (whether monsters come is asked of the rule as this is set)
            slimes, others = {}, set()
            for go in range(24):    # (seventy is the most there may be: whoever is no slime makes room)
                step_game(a, 50)
                for e in a.entities.values():
                    px, _, pz = e.spawned[0]
                    if math.hypot(px - 8.5, pz - 8.5) > 60:     # (she sees 64 far: this one may have come from another floor)
                        continue
                    where = floors[px >= 8, pz >= 8]
                    if e.type == mc.ENTITY_TYPE["kSlime"]:
                        slimes[e.uuid] = where
                    elif e.type in {mc.ENTITY_TYPE[kind] for kind in COMMON_MONSTERS}:
                        others.add(where)
                run_command(a, "kill @e[type=!player,type=!slime]")
                step_game(a, 20)
                if go >= 3 and others == {50, 51, 69, 70} and (moon == "new" or set(slimes.values()) >= {51, 69}):
                    break           # (by the full moon they may take their time to come to both floors; by the new one none ever does)
            assert others == {50, 51, 69, 70}, (moon, others)
            assert set(slimes.values()) == ({51, 69} if moon == "full" else set()), (moon, slimes)
            run_command(a, "gamerule spawn_mobs false")
            _cubes_gone(a)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)
