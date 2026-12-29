# SPDX-License-Identifier: GPL-3.0-or-later
# The frostbite (server/mobs/mob_frostbite.cpp), what becomes one and what one becomes (mob_monsters.cpp), and its ball of ice
# (server/entities/projectiles.cpp). How a drowned throws, which fights much the same: drowned.py, whose helpers are used here.
FROST_FLAG, FROST_DROWNS = mc.ZOMBIE_DATA["kFrostbiteConversion"], mc.ZOMBIE_DATA["kDrownedConversion"]
FROST_BALL = _holding("ice_ball")
HOSTILE = 5         # SoundSource, by ordinal (NEUTRAL: run.py)


def _frostbite(a: Client, x: float, y: float, z: float, *more: str):
    return _mob(a, "kFrostbite", f"summon frostbite {x} {y} {z} {{{','.join(more)}}}")


def _frost_shakes(e, flag: int = FROST_FLAG) -> bool:
    return e.data.get(flag, (0, False))[1]


@test()
def frostbite_is_what_a_zombie_becomes_in_powder_snow(srv: Server):
    """Zombie's freezingTracker: a hundred and forty ticks in powder snow, then it shakes for three hundred (shown:
    DATA_FROSTBITE_CONVERSION_ID) and is a frostbite, heard by level event 1056; a husk and a drowned become a zombie (1041, 1058). A
    young one is a young one then, and it has its name. One that wears leather does not freeze (isWearingFreezeImmuneWearables), nor
    does a zombie villager, a zombified piglin or a frostbite (convertsWhenFreezing), or one that is not in the snow."""
    a = monster_start(srv)
    x, y, z = math.floor(SPAWN[0]) + 3, SPAWN[1], math.floor(SPAWN[2]) - 4
    y = math.floor(y)
    who = (("zombie", "kZombie", ',CustomName:"Kay"'), ("husk", "kHusk", ""), ("drowned", "kDrowned", ""), ("zombie", "kZombie", ",IsBaby:1b"),
           ("zombie", "kZombie", ',equipment:{feet:{id:"minecraft:leather_boots"}}'), ("zombie_villager", "kZombieVillager", ""),
           ("zombified_piglin", "kZombifiedPiglin", ""), ("frostbite", "kFrostbite", ""))
    mobs = []
    for i, (name, kind, more) in enumerate(who):
        run_command(a, f"fill {x + 2 * i} {y} {z} {x + 2 * i} {y + 1} {z} powder_snow")
        mobs.append(_mob(a, kind, f"summon {name} {x + 2 * i + 0.5} {y} {z + 0.5} {{{NO_SPEED},FreezingTime:120,Tags:[m{i}]{more}}}"))
    dry = _mob(a, "kZombie", f"summon zombie {x + 0.5} {y} {z + 4.5} {{{NO_SPEED},FreezingTime:120,Tags:[dry]}}")
    first = _until(a, lambda: _frost_shakes(mobs[0]), 30)
    assert first in (20, 21), first
    assert [_frost_shakes(e) for e in mobs] == [True] * 4 + [False] * 4 and not _frost_shakes(dry), [e.data for e in mobs]
    assert _entity_tag(a, "@e[tag=m0,limit=1]", "FrostbiteConversionTime") == "300"
    # What is kept is kept where it is of use alone: InWaterTime of a husk, not of a drowned.
    assert _entity_tag(a, "@e[tag=m1,limit=1]", "InWaterTime") in ("0", "-1") and not _trader_is(a, "@e[tag=m2,limit=1]", "InWaterTime")
    assert _trader_is(a, "@e[tag=m2,limit=1]", "FreezingTime") and not _trader_is(a, "@e[tag=m5,limit=1]", "FreezingTime")

    step_game(a, 299)
    assert all(e.id in a.entities for e in mobs)
    mark = len(a.level_events)
    step_game(a, 2)
    assert [e.id in a.entities for e in mobs] == [False] * 4 + [True] * 4 and dry.id in a.entities
    assert sorted(kind for kind, *_ in a.level_events[mark:]) == [1041, 1056, 1056, 1058], a.level_events[mark:]
    by_place = {round(e.pos[0] - x - 0.5) // 2: e for e in a.entities.values() if e.pos[2] == z + 0.5}
    T = mc.ENTITY_TYPE
    assert [by_place[i].type for i in range(4)] == [T["kFrostbite"], T["kZombie"], T["kZombie"], T["kFrostbite"]], by_place
    assert by_place[3].data[mc.ZOMBIE_DATA["kBaby"]] == (mc.SERIALIZER["kBoolean"], True), by_place[3].data
    assert _entity_tag(a, "@e[tag=m0,limit=1]", "CustomName") == '"Kay"'


@test()
def frostbite_drowns_to_a_zombie(srv: Server):
    """Frostbite.convertsToWhenDrowning: a zombie, by level event 1057, as a husk does - and that one, going on in the water, would
    be a drowned."""
    a = monster_start(srv)
    fx, fz = math.floor(SPAWN[0]) + 3, math.floor(SPAWN[2]) - 3
    run_command(a, f"fill {fx} -63 {fz} {fx + 2} -61 {fz + 2} water")
    one = _frostbite(a, fx + 1.5, -63, fz + 1.5, NO_SPEED, "InWaterTime:590", "Tags:[f]")
    shakes = _until(a, lambda: _frost_shakes(one, FROST_DROWNS), 20)
    assert shakes in (10, 11) and _entity_tag(a, "@e[tag=f,limit=1]", "DrownedConversionTime") == "300", shakes
    mark = len(a.level_events)
    step_game(a, 301)
    assert not of_type(a, "kFrostbite") and len(of_type(a, "kZombie")) == 1
    assert [kind for kind, *_ in a.level_events[mark:]] == [1057], a.level_events[mark:]


@test()
def frostbite_throws_its_ball_and_keeps_it(srv: Server):
    """With a ball of ice in its hand a frostbite throws from afar (RangedZombieRangedAttackGoal): one every
    "floor(dist / 16 * (max - min) + min)" ticks - on normal between twenty and forty, on hard between fifteen and thirty, on easy sixty -,
    which hurts by a third more than it is fast, rounded up, breaks with a sound of its own, and leaves its hand as full as it was."""
    a = monster_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    run_command(a, "effect give @s resistance 1000 4 true")
    one = _frostbite(a, x + 8, y, z, NO_SPEED, FROST_BALL, _hurt_by("Alice"), "Tags:[f]")
    assert one.equipment[mc.EQUIPMENT_SLOT["kMainhand"]] == plain("kIceBall")
    for hard, every in (("normal", 30), ("hard", 22), ("easy", 60)):
        run_command(a, f"difficulty {hard}")
        seen, ticks = set(of_type(a, "kIceBall")), []
        for tick in range(1, 200):
            step_game(a, 1)
            if new := set(of_type(a, "kIceBall")) - seen:
                seen |= new
                ticks.append(tick)
                if len(ticks) == 3:
                    break
        # (The first is counted by the difficulty that was. Of the ticks between two there is none that is drawn.)
        assert ticks[2] - ticks[1] == every, (hard, ticks)
    assert {"RangedZombieRangedAttackGoal"} <= set(_running(a, one)) and "RangedZombieMeleeAttackGoal" not in _running(a, one), _running(a, one)
    assert one.equipment[mc.EQUIPMENT_SLOT["kMainhand"]] == plain("kIceBall")
    heard = [s for s in a.sounds if s[0] == mc.SOUND["kEntityFrostbiteThrow"]]
    assert len(heard) >= 9 and all(s[1] == HOSTILE for s in heard), heard

    # What it does. (Off by six degrees at the most on normal: at eight blocks nearly every one hits.)
    run_command(a, "difficulty normal")
    run_command(a, "effect clear @s")
    assert a.health == 20.0, a.health
    assert _until(a, lambda: a.health < 20.0, 400) is not None, "ten balls of ice missed"
    assert a.health in (17.0, 18.0), a.health             # (1.6 a tick, and slower on its way, times 1.3)
    assert any(s[0] == mc.SOUND["kEntityIceBallBreak"] for s in a.sounds)
    assert not [e for e in a.effect_log if e[1] == a.entity_id and e[2] == mc.EFFECT["kFreezing"]], a.effect_log


@test()
def frostbite_freezes_whom_it_hits(srv: Server):
    """Near, or with nothing to throw, a frostbite hits (RangedZombieMeleeAttackGoal: once in thirty ticks), and who is hit is freezing
    for sixty ticks (Frostbite.doHurtTarget); with a ball in its hand too."""
    a = monster_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    for held in ("Tags:[f]", FROST_BALL):
        run_command(a, "effect clear @s")
        run_command(a, "effect give @s instant_health 1 4 true")
        settle(a)
        mark, had = len(a.effect_log), a.health
        one = _frostbite(a, x + 1.2, y, z, NO_SPEED, held, _hurt_by("Alice"))
        assert _until(a, lambda: a.health < had, 60) is not None and a.health == had - 3.0, (held, a.health, had)      # noqa: B023
        told = [e[3:5] for e in a.effect_log[mark:] if e[0] == "update" and e[1] == a.entity_id and e[2] == mc.EFFECT["kFreezing"]]
        assert told == [(0, 60)], a.effect_log[mark:]
        assert "RangedZombieMeleeAttackGoal" in _running(a, one) and not of_type(a, "kIceBall"), _running(a, one)
        had = a.health
        assert _until(a, lambda: a.health < had, 60) == 30, "MELEE_ATTACK_TICKS"       # noqa: B023
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)


@test()
def frostbite_throws_from_afar_and_at_who_cannot_be_reached(srv: Server):
    """RangedZombie.shouldDoRangedAttack: it begins to throw at who is five blocks off or further, goes on until they are within three, and
    then comes for them until they are five off again. Nearer than that it throws all the same at who it cannot hit and finds no way to: who
    stands on a post beside it."""
    a = monster_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    run_command(a, "effect give @s resistance 1000 4 true")
    FAR, NEAR = "RangedZombieRangedAttackGoal", "RangedZombieMeleeAttackGoal"
    one = _frostbite(a, x + 4, y, z, NO_SPEED, FROST_BALL, _hurt_by("Alice"))
    fights = lambda: [name for name in _running(a, one) if name in (FAR, NEAR)]        # noqa: E731
    # (How far she is from it. A MeleeAttackGoal looks once in twenty ticks, and both are asked every other one.)
    for off, runs in ((4.0, NEAR), (6.0, FAR), (4.0, FAR), (2.5, NEAR), (4.0, NEAR), (5.5, FAR)):
        a.go(x + 4 - off, y, z, True)
        step_game(a, 30)
        assert fights() == [runs], (off, fights())
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)

    run_command(a, f"fill {math.floor(x) + 3} {math.floor(y)} {math.floor(z)} {math.floor(x) + 3} {math.floor(y) + 2} {math.floor(z)} stone")
    run_command(a, f"tp @s {math.floor(x) + 3.5} {math.floor(y) + 3} {math.floor(z) + 0.5}")
    one = _frostbite(a, x + 1, y, z, NO_SPEED, FROST_BALL, _hurt_by("Alice"))
    before = set(of_type(a, "kIceBall"))
    assert _until(a, lambda: set(of_type(a, "kIceBall")) - before, 80) is not None and fights() == [FAR], fights()


@test()
def frostbite_comes_with_a_ball_or_with_nothing(srv: Server):
    """Frostbite.populateDefaultEquipmentSlots: one in four has a ball of ice, and none has anything of a zombie's - no armour, on hard
    either. It has twenty-four points and goes at 0.21."""
    a = monster_start(srv)
    run_command(a, "difficulty hard")
    x, y, z = SPAWN
    _ask_all(a, [f"summon frostbite {x + 3 + i % 8} {y} {z - 4 + i // 8}" for i in range(64)])
    settle(a)
    all_of_them = list(of_type(a, "kFrostbite").values())
    held = [e.equipment for e in all_of_them if e.equipment]
    # (Sixteen of sixty-four, give or take three and a half: that fewer than four or more than thirty have one is one in ten thousand.)
    assert len(all_of_them) == 64 and 4 <= len(held) <= 30, len(held)
    assert all(set(e) == {mc.EQUIPMENT_SLOT["kMainhand"]} and e[mc.EQUIPMENT_SLOT["kMainhand"]][0] == I["kIceBall"] for e in held), held
    one = _frostbite(a, x + 14, y, z, "NoAI:1b")
    assert _attribute(a, [one], "max_health base get") == [24.0]
    assert _attribute(a, [one], "movement_speed base get") == [f32(0.21)]


@test()
def an_ice_ball_hurts_as_hard_as_it_is_fast(srv: Server):
    """ThrowableBallProjectile.onHitEntity: a ball of ice does "ceil(clamp(speed * 1.3f, 0, ..))", with what its first tick takes off its
    speed; a snowball nothing, and three to a blaze. Either is seen to break (entity event 3), the ice is heard (ICE_BALL_BREAK, at half
    the volume). A wither below half its health is not hurt by it, nor is a dragon that sits (#cannot_hurt_perching_ender_dragon)."""
    a = wet_start(srv)
    x, y, z = SPAWN
    ball = lambda kind, at, speed: _mob(a, "kIceBall" if kind == "ice_ball" else "kSnowball",                      # noqa: E731
                                        f"summon {kind} {at[0] - 1} {at[1] + 0.7} {at[2]} {{NoGravity:1b,Motion:[{speed}d,0d,0d]}}")
    for i, (speed, want) in enumerate(((0.5, 1), (1.5, 2), (4.0, 6), (7.0, 10))):
        at = (x + 6, y, z - 6 + 3 * i)
        _mob(a, "kCow", f"summon cow {at[0]} {at[1]} {at[2]} {{NoAI:1b,Tags:[c{i}],Health:40f,attributes:[{{id:\"minecraft:max_health\",base:40d}}]}}")
        mark, broke = len(a.sounds), len(a.entity_log)
        thrown = ball("ice_ball", at, speed)
        assert _until(a, lambda: thrown.id not in a.entities, 12) is not None, speed                 # noqa: B023
        assert _entity_tag(a, f"@e[tag=c{i},limit=1]", "Health") == f"{40.0 - want}f", (speed, want)
        heard = [s for s in a.sounds[mark:] if s[0] == mc.SOUND["kEntityIceBallBreak"]]
        assert len(heard) == 1 and heard[0][1] == NEUTRAL and heard[0][3] == 0.5, a.sounds[mark:]
        assert ("entity_event", thrown.id, 3) in a.entity_log[broke:]
    for kind, name, left in (("kCow", "cow", 40.0), ("kBlaze", "blaze", 37.0)):
        _mob(a, kind, f'summon {name} {x + 10} {y} {z} {{NoAI:1b,Tags:[s],Health:40f,attributes:[{{id:"minecraft:max_health",base:40d}}]}}')
        mark = len(a.sounds)
        thrown = ball("snowball", (x + 10, y, z), 1.5)
        assert _until(a, lambda: thrown.id not in a.entities, 12) is not None                        # noqa: B023
        assert _entity_tag(a, "@e[tag=s,limit=1]", "Health") == f"{left}f", name
        assert not [s for s in a.sounds[mark:] if s[0] == mc.SOUND["kEntityIceBallBreak"]]
        run_command(a, "kill @e[tag=s]")
        step_game(a, 21)
    for health, hurt in ((200, True), (100, False)):
        _mob(a, "kWither", f"summon wither {x + 10} {y} {z} {{NoAI:1b,Health:{health}f,Tags:[w]}}")
        thrown = ball("ice_ball", (x + 9, y + 0.8, z), 1.5)
        assert _until(a, lambda: thrown.id not in a.entities or thrown.pos[0] > x + 12, 12) is not None     # noqa: B023
        assert (float(_entity_tag(a, "@e[tag=w,limit=1]", "Health").rstrip("f")) < health) == hurt, health
        run_command(a, "kill @e[tag=w]")
        step_game(a, 21)


@test()
def an_ice_ball_is_thrown_by_a_hand(srv: Server):
    """IceBallItem.use: as a snowball is, at a block and a half a tick, and one less in the hand of who is not creative."""
    a = wet_start(srv)
    change_mode(a, "gamemode survival")
    give(a, 36, I["kIceBall"], 3)
    run_command(a, "give @s ice_ball 3")
    hold(a, 0)
    look(a, 0.0, 0.0)
    use(a, 1, 0.0, 0.0)
    collect(a, 2)
    assert len(of_type(a, "kIceBall")) == 1 and a.slots[36] == plain("kIceBall", 2), a.slots[36]
    assert any(s[0] == mc.SOUND["kEntityIceBallThrow"] for s in a.sounds)


@test(spawn_mobs="true", level_seed=20261229)
def frostbites_and_strays_come_under_the_sky(srv: Server):
    """Monster.checkColdVariantSpawnRules: by night on frozen peaks a stray and a frostbite come up where a skeleton and a zombie do - but not
    under a roof; and in ice caves, whose biome is of #spawns_cold_variants_underground, under a roof as well. In a drift of powder snow
    nobody comes to whom it is a danger (EntityType.isBlockDangerous): a stray alone is let off (STRAY_IMMUNE_TO), a frostbite is not - and
    in ice caves alone, for in the drift it is a shade darker than under the sky (canSeeSky: 15)."""
    a = srv.client()
    join(a, "Alice", view=10)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    a.ignore = a.ignore | {"chunks_biomes"}
    run_command(a, "tick freeze")
    run_command(a, "time set 18000")
    # To the west a roof, five blocks up; to the north-east powder snow, two deep; to the south-east nothing.
    run_command(a, "fill -72 -55 -64 -1 -55 79 stone")
    run_command(a, "fill 16 -60 -64 79 -59 7 powder_snow")
    KINDS = ("kStray", "kFrostbite", "kSkeleton", "kZombie", "kCreeper", "kSpider")

    def came(biome: str, wanted: set) -> set:
        """Who came where in thirty times ten ticks, and until all of these have; peace takes them between."""
        for x in range(-72, 80, 32):
            for z in range(-64, 80, 48):
                said = said_one(a, f"fillbiome {x} -64 {z} {min(x + 31, 79)} -49 {z + 47} minecraft:{biome}")
                assert said["translate"].startswith("commands.fillbiome.success"), said
        out = set()
        for turn in range(400):
            if turn >= 30 and wanted <= out:
                break
            run_command(a, "difficulty peaceful")
            step_game(a, 1)
            run_command(a, "difficulty normal")
            known = set(a.entities)
            step_game(a, 10)
            for kind in KINDS:
                for i, e in of_type(a, kind).items():
                    x, y, z = e.spawned[0]
                    # (Well within each: a biome's edge is drawn, and one may have gone a step. Of a jockey's rider and its spider either counts.)
                    where = ("roofed" if -66 < x < -6 and y < -56 else "drifted" if 20 < x < 74 and -58 < z < 2 and y < -58 else
                             "open" if 20 < x < 74 and 14 < z < 74 and y < -58 else None)
                    if i not in known and where:
                        out.add((where, kind))
        return out

    # (Of thirty rounds some four hundred come under the roof: of a kind that may, not one, never.)
    warm = KINDS[2:]
    want = {("open", kind) for kind in KINDS} | {("roofed", kind) for kind in warm}
    assert (got := came("frozen_peaks", want)) == want, got ^ want
    want = {(where, kind) for where in ("open", "roofed") for kind in KINDS} | {("drifted", "kStray")}
    assert (got := came("ice_caves", want)) == want, got ^ want
