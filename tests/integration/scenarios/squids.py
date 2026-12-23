# SPDX-License-Identifier: GPL-3.0-or-later
# The squid and the glow squid (server/mobs/mob_squid.cpp).

SQUID_TENTACLES = 19        # EntityEvent.SQUID_ANIM_SYNCH: another stroke begins


def _squid_tank(a: Client, x: int, z: int, wide: int = 11, deep: int = 7, y: int = -60) -> None:
    """A tank of glass full of water, open above: its water from (x, y + 1, z) on, `wide` by `wide` and `deep`."""
    run_command(a, f"fill {x - 1} {y} {z - 1} {x + wide} {y + deep} {z + wide} glass")
    run_command(a, f"fill {x} {y + 1} {z} {x + wide - 1} {y + deep} {z + wide - 1} water")


def _squid_pos(a: Client, e) -> list:
    """Where it is, as the server has it: what a client is told is rounded, and only every third tick."""
    return [float(_entity_tag(a, _by_uuid(e), f"Pos[{i}]").rstrip("d")) for i in range(3)]


@test()
def test_squids_swim_by_strokes(srv: Server):
    """A squid goes by strokes (Squid.aiStep): its tentacles go round by a tenth to a fifth a tick - so one stroke, of two pi, is
    32 to 63 ticks, and with each its clients are told to begin another -, and in the last quarter of the half in which they close
    it is pushed the way SquidRandomMovementGoal drew, a fifth of a block a tick over the ground. One with NoAI strokes as well,
    and has nowhere to go: no goal gives it a way."""
    a = wet_start(srv)
    _squid_tank(a, 12, 2)
    squid = _mob(a, "kSquid", "summon squid 17.5 -56 7.5")
    still = _mob(a, "kSquid", "summon squid 13.5 -56 3.5 {NoAI:1b}")
    start, stays = _squid_pos(a, squid), _squid_pos(a, still)
    mark, furthest = len(a.entity_log), 0.0
    for _ in range(20):
        step_game(a, 10)
        furthest = max(furthest, math.dist(start, _squid_pos(a, squid)))
    for one in (squid, still):
        strokes = sum(1 for name, what in log_of(a, one.id, mark) if name == "entity_event" and what == SQUID_TENTACLES)
        # (200 / 62.9 and 200 / 31.4)
        assert 3 <= strokes <= 6, (one is squid, strokes)
    # A push is four ticks at the least, of 0.2 each over the ground: and there were three.
    assert furthest > 0.8, furthest
    assert _squid_pos(a, still) == stays, (_squid_pos(a, still), stays)


@test()
def test_squids_leave_ink_behind(srv: Server):
    """Squid.hurtServer: a squid that somebody hurt - within the last hundred ticks - leaves ink where it was (spawnInk): it is
    heard, and thirty drops fly off, each a packet of its own with a count of nought, whose spread is its way: a block down and up
    to 0.3 to the sides, times 0.3 to 2.3 (of a young one 0.1 to 2.1). One that nobody hurt leaves none - and what hurt it is told that it did
    not, though it did: "return false"."""
    a = wet_start(srv)
    _squid_tank(a, 12, 2)
    ink, squirt = mc.PARTICLE["kSquidInk"], mc.SOUND["kEntitySquidSquirt"]

    def hurt(e, by: str) -> tuple:
        """What a point of damage is answered with, the ink of it and how often it was heard."""
        sounds, drops = len(a.sounds), len(a.particles)
        (said,) = run_command(a, f"damage {_by_uuid(e)} 1 {by}")["said"]
        return said, [p for p in a.particles[drops:] if p[0] == ink], [s[0] for s in a.sounds[sounds:]].count(squirt)

    for young, least, most in ((False, 0.3, 2.3), (True, 0.1, 2.1)):
        squid = _mob(a, "kSquid", f"summon squid 17.5 -56 7.5 {{Health:10f{',Age:-24000' if young else ''}}}")
        assert hurt(squid, "minecraft:cactus") == (failure(tr("commands.damage.invulnerable")), [], 0)
        assert _entity_tag(a, _by_uuid(squid), "Health") == "9.0f"
        run_command(a, "kill " + _by_uuid(squid))
        # (Another, that has not been ticked: it is upright, so its ink is right below it - half a block down.)
        squid = _mob(a, "kSquid", f"summon squid 17.5 -56 7.5 {{Health:10f{',Age:-24000' if young else ''}}}")
        said, drops, heard = hurt(squid, "minecraft:player_attack by @s")
        assert said["translate"] == "commands.damage.success" and heard == 1 and len(drops) == 30, (said, heard, drops)
        assert _entity_tag(a, _by_uuid(squid), "Health") == "9.0f"
        assert {(p[1], p[4]) for p in drops} == {((17.5, -56.5, 7.5), 0)}, drops
        for _, _, way, _, _ in drops:
            assert way[1] < 0 and abs(way[0]) <= 0.301 * -way[1] and abs(way[2]) <= 0.301 * -way[1], way
            assert least - 1e-3 <= -way[1] <= most, way
        run_command(a, "kill " + _by_uuid(squid))


@test()
def test_squids_flee_from_who_hurt_them(srv: Server):
    """SquidFleeGoal: in water, from whoever hurt it within the last hundred ticks and is within ten blocks - three times as far on
    as it is from there, a twentieth a tick. Of one twelve blocks off it takes no notice; from one two blocks west of it it goes
    east, and it is over with that when it has forgotten who it was."""
    a = wet_start(srv)
    a.send("debug_subscription_request", mc.debug_subscription_request("kGoalSelectors"))
    settle(a)
    _squid_tank(a, 10, 2, wide=17)
    squid = _mob(a, "kSquid", "summon squid 23.5 -56 9.5")
    far = _mob(a, "kCow", "summon cow 11.5 -56 9.5 {NoAI:1b}")
    flees = lambda: "SquidFleeGoal" in _running(a, squid)       # noqa: E731
    hit = f"damage {_by_uuid(squid)} 1 minecraft:mob_attack by "
    run_command(a, hit + _by_uuid(far))
    run_command(a, f"tp {_by_uuid(squid)} 23.5 -56 9.5")        # (nor is it thrown nearer)
    step_game(a, 1)
    assert not flees() and "SquidRandomMovementGoal" in _running(a, squid), _running(a, squid)
    run_command(a, "kill " + _by_uuid(squid))
    squid = _mob(a, "kSquid", "summon squid 16.5 -56 9.5")
    near = _mob(a, "kCow", "summon cow 14.5 -56 9.5 {NoAI:1b}")
    run_command(a, f"damage {_by_uuid(squid)} 1 minecraft:mob_attack by {_by_uuid(near)}")
    step_game(a, 2)
    assert flees(), _running(a, squid)
    step_game(a, 66)        # (a stroke, and its push, are 63 at the most)
    assert _squid_pos(a, squid)[0] > 18.5, _squid_pos(a, squid)
    step_game(a, 40)
    assert not flees(), _running(a, squid)


@test()
def test_squids_fall_on_land(srv: Server):
    """The tail of Squid.aiStep out of the water: nothing carries it on - what velocity it had it goes by once - and it falls by its
    gravity, less a fiftieth of all of it: "setDeltaMovement(0.0, (yd - getGravity()) * getAirDrag(), 0.0)". With levitation it rises
    by a twentieth of a block for each level."""
    a = wet_start(srv)
    x, z = 14.5, 8.5
    squid = _mob(a, "kSquid", f"summon squid {x} -54 {z} {{Motion:[0.5d,0.0d,0.0d]}}")
    step_game(a, 8)
    y, v, drag = -54.0, 0.0, f32(0.98)
    for _ in range(8):
        y, v = y + v, (v - 0.08) * drag
    at = _squid_pos(a, squid)
    assert at[0] == x + 0.5 and at[2] == z and abs(at[1] - y) < 1e-9, (at, y)
    step_game(a, 30)
    assert _squid_pos(a, squid) == [x + 0.5, -60.0, z], _squid_pos(a, squid)
    rises = _mob(a, "kSquid", f'summon squid {x} -50 {z + 4} {{active_effects:[{{id:"minecraft:levitation",duration:200,amplifier:1b}}]}}')
    step_game(a, 21)
    # (Twenty times 0.1 * 0.98 behind the first tick.)
    assert abs(_squid_pos(a, rises)[1] - (-50.0 + 20 * 0.1 * drag)) < 1e-9, _squid_pos(a, rises)


@test()
def test_squids_that_glow_go_dark(srv: Server):
    """GlowSquid.hurtServer: one that somebody hurt is dark for a hundred ticks, which its clients count with it, and
    leaves an ink of its own, that glows, with a sound of its own; one that nobody hurt goes on glowing. What is left of it is kept
    in its tag."""
    a = wet_start(srv)
    _squid_tank(a, 12, 2)
    dark = mc.GLOW_SQUID_DATA["kDarkTicksRemaining"]
    squid = _mob(a, "kGlowSquid", "summon glow_squid 17.5 -56 7.5")
    left = lambda: squid.data.get(dark, (0, 0))[1]      # noqa: E731
    run_command(a, f"damage {_by_uuid(squid)} 1 minecraft:cactus")
    step_game(a, 11)        # (it is not hurt by as much again for ten ticks)
    assert left() == 0
    sounds, drops = len(a.sounds), len(a.particles)
    run_command(a, f"damage {_by_uuid(squid)} 1 minecraft:player_attack by @s")
    assert [p[0] for p in a.particles[drops:]].count(mc.PARTICLE["kGlowSquidInk"]) == 30, a.particles[drops:]
    assert mc.PARTICLE["kSquidInk"] not in [p[0] for p in a.particles[drops:]]
    assert mc.SOUND["kEntityGlowSquidSquirt"] in [s[0] for s in a.sounds[sounds:]], a.sounds[sounds:]
    assert _entity_tag(a, _by_uuid(squid), "DarkTicksRemaining") == "100"
    step_game(a, 30)
    settle(a)
    assert _entity_tag(a, _by_uuid(squid), "DarkTicksRemaining") == "70" and left() == 70, left()
    step_game(a, 80)
    settle(a)
    assert _entity_tag(a, _by_uuid(squid), "DarkTicksRemaining") == "0" and left() == 0, left()


@test()
def test_squids_have_young_of_their_kind(srv: Server):
    """A squid's egg on a squid (Mob.checkAndHandleImportantInteractions: getBreedOffspring) has a young one where it is, a glow squid's
    on a glow squid - and the one's on the other nothing of the kind."""
    a = wet_start(srv)
    _squid_tank(a, 10, 4, wide=9, deep=2)
    BOOL, baby = mc.SERIALIZER["kBoolean"], mc.AGEABLE_DATA["kBaby"]
    for kind, name, z in (("kSquid", "squid", 7.5), ("kGlowSquid", "glow_squid", 10.5)):
        one = _mob(a, kind, f"summon {name} 10.6 -59 {z} {{NoAI:1b}}")
        known = set(a.entities)
        _use_on(a, one, I[kind + "SpawnEgg"])
        (young,) = [e for eid, e in a.entities.items() if eid not in known]
        assert young.type == one.type and young.data.get(baby) == (BOOL, True), (young.type, young.data)
        known = set(a.entities)
        _use_on(a, one, I["kGlowSquidSpawnEgg" if kind == "kSquid" else "kSquidSpawnEgg"])
        assert [e for eid, e in a.entities.items() if eid not in known and e.type == one.type] == []
