# SPDX-License-Identifier: GPL-3.0-or-later
# A spear in a mob's hand (server/mobs/goals_weapons.cpp, item_use.cpp: SpearUseGoal, KineticWeapon, LivingEntity.stabAttack), and what
# one that a player holds out does to who comes at it.
#
# How fast one of them is: on the ground a mob is given its speed times 0.98 of its speed a tick and keeps 0.546 of what it had
# (LivingEntity.travelInAir on a floor of friction 0.6), so it goes speed^2 * 0.98 / 0.454 blocks a tick once it is on its way - after
# five ticks as good as that. A spear counts blocks a second (KineticWeapon.getMotion: "scale(20.0)") along the look of who holds it.

SPEAR = 'equipment:{mainhand:{id:"minecraft:iron_spear"}}'
D_USES = mc.DATA["kLivingEntityFlags"]


def _spears_uses(e) -> bool:
    """LivingEntity's flags: it uses what its main hand holds (LIVING_ENTITY_FLAG_IS_USING, and not the off hand's bit)."""
    return e.data.get(D_USES, (0, 0))[1] == 1


def _spears_gone(a: Client) -> None:
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)


def _spears_whole(a: Client) -> None:
    run_command(a, "effect clear @s")
    run_command(a, "effect give @s instant_health 1 20 true")
    step_game(a, 2)
    assert a.health == 20.0, a.health


@test()
def test_spears_a_zombie_runs_at_you_with_it(srv: Server):
    """Whoever is a zombie and holds a spear has no use for its fists: it holds the spear out as soon as it is within ten blocks, runs at
    whom it is after and hurts by its own attack and 0.95 points a block a second - two more for a zombie and a husk (2.28), three for a
    zombified piglin, whom its anger has run faster (3.38) - from between one and two and a quarter blocks along its look; then it runs
    on, away, and comes again, until the spear is one that hurts no more (237 ticks). Without the goal it comes and hits with its
    fist, by three or five and from a block and a half."""
    a = monster_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    for kind, name, points in (("kHusk", "husk", 5.0), ("kZombifiedPiglin", "zombified_piglin", 8.0), ("kZombie", "zombie", 5.0)):
        _spears_whole(a)
        mob = _mob(a, kind, f"summon {name} {x + 9} {y} {z} {{{SPEAR},{_hurt_by('Alice')}}}")
        step_game(a, 2)
        assert "SpearUseGoal" in _running(a, mob) and "ZombieAttackGoal" not in _running(a, mob), (name, _running(a, mob))
        assert _spears_uses(mob) and mob.data[mc.MOB_DATA["kMobFlags"]][1] & 4, (name, mob.data)
        had, told = a.health, len(a.entity_log)
        assert _until(a, lambda: a.health < had, 80) is not None, (name, mob.pos)
        assert had - a.health == points, (name, had, a.health)
        # (Along its look to her box: 2.25, a tick of its own way, half of her three fifths and the hitbox's margin - and where it is
        # may have been told two ticks ago.)
        assert 2.0 < _flat_distance(mob, x, z) < 3.0, (name, mob.pos)
        assert a.damage_events[-1][:4] == (a.entity_id, mc.DAMAGE_TYPE["minecraft:spear"], mob.id, mob.id), (name, a.damage_events[-1])
        assert ("entity_event", mob.id, 2) in [e[:3] for e in a.entity_log[told:]], "EntityEvent.KINETIC_HIT"
        if name != "zombie":
            _spears_gone(a)

    # On past her, or back where it came from: six blocks off or so - and at her again.
    assert _until(a, lambda: _flat_distance(mob, x, z) > 4.0, 80) is not None, mob.pos
    assert _spears_uses(mob)
    had = a.health
    assert _until(a, lambda: a.health < had, 160) is not None, mob.pos
    assert had - a.health in (3.0, 4.0, 5.0), (had, a.health)       # (it has less of a run-up)
    # Its time is up: the spear is down, and it goes off - nine to eleven blocks from her, if it goes straight.
    run_command(a, "effect give @s regeneration 100 4 true")
    assert _until(a, lambda: not _spears_uses(mob), 260) is not None, mob.data
    assert _until(a, lambda: _flat_distance(mob, x, z) > 5.0, 100) is not None, mob.pos
    assert _until(a, lambda: _spears_uses(mob), 200) is not None, (mob.data, _running(a, mob))      # (...and all of it anew)


@test()
def test_spears_are_held_out_by_who_has_somebody_near(srv: Server):
    """SpearUseGoal: from further than ten blocks it comes with its spear up; after nobody it does nothing with it; and a spear in the other
    hand is none (it asks getMainHandItem): it goes and hits by three, as any zombie does."""
    a = monster_start(srv)
    x, y, z = SPAWN
    idle = _mob(a, "kZombie", f"summon zombie {x + 6} {y} {z} {{{SPEAR},{NO_SPEED}}}")
    step_game(a, 60)
    assert "SpearUseGoal" not in _running(a, idle) and not _spears_uses(idle), (_running(a, idle), idle.data)
    _spears_gone(a)

    change_mode(a, "gamemode survival")
    far = _mob(a, "kZombie", f"summon zombie {x + 13} {y} {z} {{{SPEAR},{_hurt_by('Alice')}}}")
    step_game(a, 2)
    assert "SpearUseGoal" in _running(a, far) and not _spears_uses(far), (_running(a, far), far.data)
    assert _until(a, lambda: _spears_uses(far), 80) is not None, far.pos
    # (It looks in every second tick, and goes a ninth of a block in one; where it is may have been told a tick or two ago.)
    assert 9.5 < _flat_distance(far, x, z) < 10.3, far.pos
    _spears_gone(a)

    _spears_whole(a)
    other = 'equipment:{offhand:{id:"minecraft:iron_spear"}}'
    left = _mob(a, "kZombie", f"summon zombie {x + 6} {y} {z} {{{other},{_hurt_by('Alice')}}}")
    step_game(a, 2)
    assert "ZombieAttackGoal" in _running(a, left) and "SpearUseGoal" not in _running(a, left), _running(a, left)
    assert _until(a, lambda: a.health < 20.0, 80) is not None, left.pos
    assert a.health == 17.0 and a.damage_events[-1][1] == mc.DAMAGE_TYPE["minecraft:mob_attack"], (a.health, a.damage_events[-1])
    assert D_USES not in left.data, left.data


@test()
def test_spears_at_full_speed_throw_a_rider_off(srv: Server):
    """KineticWeapon.damageEntities, of a mob: it needs a fifth of the speeds a player does (`actionFactor`) - an iron spear gets whom it
    touches off what they sit on from 2.2 blocks a second on, and throws and hurts them from 1.02 and 0.92. A zombie of 0.3 comes at
    3.8 along its look, up at a cow on a pig: three points more than its own three, and the cow is off. One of 0.2 comes at 1.7: one point
    more, and it sits."""
    a = monster_start(srv)
    x, y, z = SPAWN
    tough = 'NoAI:1b,attributes:[{id:"minecraft:max_health",base:200d}],Health:200f'
    for speed, health, sits in ((0.2, 196.0, True), (0.3, 194.0, False)):
        pig = _mob(a, "kPig", f"summon pig {x + 9} {y} {z} " + _on("NoAI:1b,OnGround:1b,", "cow", tough))
        (cow,) = of_type(a, "kCow").values()
        assert pig.passengers == [cow.id]
        zombie = _mob(a, "kZombie", f'summon zombie {x + 3} {y} {z} {{{SPEAR},attributes:[{{id:"minecraft:movement_speed",base:{speed}d}}],'
                                    f"{_hurt_by(cow)}}}")
        assert _until(a, lambda: cow.data[D_HEALTH][1] != 200.0, 80) is not None, (speed, zombie.pos)
        assert (cow.data[D_HEALTH][1], cow.id in pig.passengers) == (health, sits), (speed, cow.data, pig.passengers)
        _spears_gone(a)


@test()
def test_spears_hurt_who_runs_into_one(srv: Server):
    """KineticWeapon.damageEntities asks how fast whom it touches comes: how far that came in its last tick (Entity.getKnownSpeed:
    lastKnownSpeed), not what is left of its velocity by then. Alice stands with an iron spear held out, which hurts from 4.6 blocks a
    second between the two of them. A zombie of 0.4 runs into it at 6.9 - its velocity, a tick's friction later, is 3.8 -, and has seven
    points of it: her own one, and floor(6.9 * 0.95). One of 0.3 comes at 3.9, and has none."""
    a = monster_start(srv)
    x, y, z = SPAWN
    give(a, 36, I["kIronSpear"])
    hold(a, 0)
    change_mode(a, "gamemode survival")
    look(a, -90.0, 0.0)
    comes = lambda speed: _mob(a, "kZombie", f'summon zombie {x + 9} {y} {z} {{attributes:[{{id:"minecraft:movement_speed",base:{speed}d}},'     # noqa: E731
                                             f'{{id:"minecraft:armor",base:0d}}],{_hurt_by("Alice")}}}')
    health = lambda e: e.data.get(D_HEALTH, (0, 20.0))[1]      # noqa: E731

    fast = comes(0.4)
    use(a, 1, -90.0, 0.0)
    assert _until(a, lambda: health(fast) < 20.0, 24) is not None, fast.pos
    assert health(fast) == 13.0 and a.damage_events[-1][:4] == (fast.id, mc.DAMAGE_TYPE["minecraft:spear"], a.entity_id, a.entity_id), \
        (fast.data, a.damage_events[-1])
    a.send("player_action", varint(6) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))       # RELEASE_USE_ITEM
    _spears_gone(a)

    _spears_whole(a)
    slow = comes(0.3)
    use(a, 2, -90.0, 0.0)
    step_game(a, 30)        # (all at once: what she holds out hurts for 237 of her own ticks, and those go on while the game stands)
    assert health(slow) == 20.0 and _flat_distance(slow, x, z) < 4.5, (slow.data, slow.pos)


@test()
def test_spears_reach_further_than_a_fist_and_not_as_near(srv: Server):
    """Mob.isWithinMeleeAttackRange, of who hits with a spear as with anything else, for its class has no SpearUseGoal - a wither skeleton: between
    its box and hers there may be two and a quarter blocks and must be one (its ATTACK_RANGE, half of a player's) - where a sword's are
    0.83 and nought. Each stands where it is put; she is 0.65 nearer to its box than to its middle."""
    a = monster_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    hits = {}
    for weapon, off in (("stone_sword", 1.2), ("stone_sword", 2.4), ("iron_spear", 1.2), ("iron_spear", 2.4), ("iron_spear", 3.2)):
        _spears_whole(a)
        mob = _mob(a, "kWitherSkeleton", f'summon wither_skeleton {x + off} {y} {z} {{equipment:{{mainhand:{{id:"minecraft:{weapon}"}}}},{NO_SPEED},'
                                         f"{_hurt_by('Alice')}}}")
        told = len(a.damage_events)
        hits[weapon, off] = _until(a, lambda: any(cause == mob.id for _, _, cause, _, _ in a.damage_events[told:]), 60) is not None
        assert not _spears_uses(mob), mob.data
        _spears_gone(a)
    assert hits == {("stone_sword", 1.2): True, ("stone_sword", 2.4): False, ("iron_spear", 1.2): False, ("iron_spear", 2.4): True,
                    ("iron_spear", 3.2): False}, hits


@test()
def test_spears_measure_a_dragon_by_how_far_it_came(srv: Server):
    """Entity.computeSpeed is everybody's, a dragon's too: it moves by its velocity and only then loses a twentieth to a fifth of it, and a
    spear that is held out hurts by the way it came in its last tick. One is flung at Alice, who stands on a block in the air; what it
    loses when her spear touches it is her own point and 0.95 a block a second of that way, of which a dragon takes a quarter and one
    (EnderDragon.hurt: it is hit as its body is)."""
    a = wet_start(srv)
    x, y, z = SPAWN[0], SPAWN[1] + 12, SPAWN[2]
    run_command(a, f"setblock {math.floor(x)} {math.floor(y) - 1} {math.floor(z)} stone")
    run_command(a, f"tp @s {x} {y} {z} -90 0")
    give(a, 36, I["kIronSpear"])
    hold(a, 0)
    change_mode(a, "gamemode survival")
    settle(a)
    use(a, 1, -90.0, 0.0)
    collect(a, 16, teleports=[])            # (ready in twelve of her ticks, which go on while the game stands)
    # Its wing, two blocks up and four to six and a half beside it, is on her level: she reaches it when its middle is eleven off.
    _, asked = _dragon(a, x + 14.5, y - 1.5, z, "Motion:[-1.2d,0.0d,0.0d]")
    was, whole = [asked("Pos[0]")], asked("Health")
    for _ in range(12):
        step_game(a, 1)
        was.append(asked("Pos[0]"))
        if (now := asked("Health")) != whole:
            break
    assert now != whole and len(was) > 3, (was, now)
    came = was[-3] - was[-2]                # (as its last tick began, less where it was as the one before that did)
    points = 1 + math.floor(came * 20.0 * f32(0.95))
    assert abs(whole - now - (points / 4 + 1)) < 1e-4, (whole - now, points, came, was)
