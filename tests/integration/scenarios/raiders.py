# SPDX-License-Identifier: GPL-3.0-or-later
# The witch, the ravager and the pillager (server/mobs/mob_witch.cpp, mob_ravager.cpp, mob_pillager.cpp): what each does of its own.
# What raiders do together - patrols, waves, the captain - are the scenarios of raids.

WITCH_DRINKS = mc._constants("entities.hpp", "witch")["kUsingItem"]
POTION_OF = 'components."minecraft:potion_contents".potion'
SPEED_BASE = 'attributes[{id:"minecraft:movement_speed"}].base'


def _raiders_gone(a: Client) -> None:
    """Nobody is there but the player, nor what they left - and no blow of theirs counts any more."""
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    run_command(a, "kill @e[type=!player]")
    step_game(a, 1)


def _raiders_until(a: Client, done, ticks: int, why: str) -> int:
    """Steps a tick at a time until `done()`: how many it took."""
    for tick in range(ticks):
        if done():
            return tick
        step_game(a, 1)
    raise AssertionError(why)


@test()
def test_raiders_a_witch_drinks_what_she_needs(srv: Server):
    """Witch.aiStep: with her eyes under water she drinks water breathing, on fire fire resistance, hurt healing, and after somebody
    who is more than eleven blocks off swiftness. She is seen to hold the bottle and to drink, stands still for it - a quarter off
    her speed is all of it -, and in the thirty-third tick from then the bottle is gone and she has what was in it, for as long as
    the potion says; an instant one heals her by four in the tick after."""
    a = monster_start(srv)
    x, y, z = SPAWN
    one = "@e[type=witch,limit=1]"
    fx, fy, fz = math.floor(x) + 5, math.floor(y), math.floor(z)

    def drinks(potion: str, more: str, at: tuple, ticks: int, then) -> None:
        """A witch of this tag, there, until she has drunk what she wants first: the potion of that name. `then()`: what it gave her."""
        witch = _mob(a, "kWitch", f"summon witch {at[0]} {at[1]} {at[2]} {{{more}}}")
        speed = _attribute(a, [witch], "movement_speed base get")[0]        # (her tag has it from her first tick on)
        heard = len(a.sounds)
        drinking = lambda: witch.data.get(WITCH_DRINKS, (0, False))[1]      # noqa: E731
        _raiders_until(a, drinking, ticks, f"she drinks no {potion}")
        assert _entity_tag(a, one, "equipment.mainhand." + POTION_OF).strip('"') == f"minecraft:{potion}"
        sips = [s for s in a.sounds[heard:] if s[0] == mc.SOUND["kEntityWitchDrink"]]
        assert len(sips) == 1 and sips[0][3] == 1.0 and 0.79 < sips[0][4] < 1.21, sips
        assert abs(_attribute(a, [witch], "movement_speed get")[0] - max(speed - 0.25, 0.0)) < 1e-7
        step_game(a, 1)             # (what she holds is told with her next tick: detectEquipmentUpdates)
        assert witch.equipment[MAINHAND][:2] == (I["kPotion"], 1), witch.equipment
        step_game(a, 31)
        assert drinking(), "she is through too soon"
        step_game(a, 1)
        assert not drinking() and abs(_attribute(a, [witch], "movement_speed get")[0] - speed) < 1e-7
        then()
        step_game(a, 1)
        assert MAINHAND not in witch.equipment, witch.equipment

    def has(effect: str):
        """That one effect, all of its three minutes."""
        def told() -> None:
            assert [_entity_tag(a, one, f"active_effects[0].{key}").strip('"') for key in ("id", "duration")] == [f"minecraft:{effect}", "3600"]
        return told

    def health(points: str):
        def told() -> None:
            assert _entity_tag(a, one, "Health") == points
        return told

    # (Each of the draws is one in seven or in twenty a tick: none of so many is one time in some millions.)
    run_command(a, f"fill {fx - 1} {fy} {fz - 1} {fx + 1} {fy + 3} {fz + 1} glass")
    run_command(a, f"fill {fx} {fy} {fz} {fx} {fy + 2} {fz} water")
    drinks("water_breathing", "Invulnerable:1b", (fx + 0.5, fy, fz + 0.5), 100, has("water_breathing"))
    _raiders_gone(a)
    run_command(a, f"fill {fx - 1} {fy} {fz - 1} {fx + 1} {fy + 3} {fz + 1} air")

    drinks("fire_resistance", "Invulnerable:1b,Fire:600s", (x + 5, y, z), 100, has("fire_resistance"))
    _raiders_gone(a)

    drinks("healing", "Health:10.0f", (x + 5, y, z), 320, health("10.0f"))
    health("14.0f")()
    _raiders_gone(a)

    change_mode(a, "gamemode survival")
    drinks("swiftness", f"{NO_SPEED},{_hurt_by('Alice')}", (x + 13, y, z), 60, has("speed"))


@test()
def test_raiders_a_witch_throws_what_hurts_most(srv: Server):
    """Witch.performRangedAttack, once in sixty ticks: at who is eight blocks off or further and not slow yet slowness, at who has
    eight points of health or more and is not poisoned poison, at who is within three and not weak one time in four weakness, and
    harming else. It is a splash potion of hers, and is heard."""
    a = monster_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    for far, prepare, potions in ((9, (), {"slowness"}), (9, ("effect give @s slowness 60",), {"poison"}), (5, (), {"poison"}),
                                  (5, ("damage @s 13",), {"harming"}), (9, ("damage @s 13", "effect give @s slowness 60"), {"harming"}),
                                  (2.5, ("damage @s 13",), {"harming", "weakness"}),
                                  (2.5, ("damage @s 13", "effect give @s weakness 60"), {"harming"})):
        for line in prepare:
            run_command(a, line)
        witch = _mob(a, "kWitch", f"summon witch {x + far} {y} {z} {{{NO_SPEED},{_hurt_by('Alice')}}}")
        heard = len(a.sounds)
        # (By the goal's own count: she sees her target from the first tick on, and throws sixty ticks after.)
        _raiders_until(a, lambda: of_type(a, "kSplashPotion"), 80, f"nothing flies from {far} blocks")
        (bottle,) = of_type(a, "kSplashPotion").values()
        threw = _entity_tag(a, "@e[type=splash_potion,limit=1]", "Item." + POTION_OF).strip('"').removeprefix("minecraft:")
        assert threw in potions, (far, prepare, threw)
        assert bottle.object_data == witch.id and bottle.velocity[0] < 0, (bottle.object_data, bottle.velocity)
        cries = [s for s in a.sounds[heard:] if s[0] == mc.SOUND["kEntityWitchThrow"]]
        assert len(cries) == 1 and cries[0][3] == 1.0 and 0.8 <= cries[0][4] < 1.2, cries
        _raiders_gone(a)
        run_command(a, "effect clear @s")
        run_command(a, "effect give @s instant_health 1 4")
        settle(a, ticks=30)         # (the ticks after a blow in which nothing hurts her are over)
        assert a.health == 20.0, a.health


@test()
def test_raiders_a_ravager_stands_when_it_has_struck(srv: Server):
    """Ravager.doHurtTarget: twelve points; it is seen and heard to strike, and for ten ticks it does not move - its speed is nought,
    and then goes a tenth of the way a tick to the 0.35 of one that is after somebody (aiStep)."""
    a = monster_start(srv)
    x, y, z = SPAWN
    one = "@e[type=ravager,limit=1]"
    change_mode(a, "gamemode survival")
    ravager = _mob(a, "kRavager", f"summon ravager {x + 4} {y} {z} {{{_hurt_by('Alice')}}}")
    had, heard, log = a.health, len(a.sounds), len(a.entity_log)
    _raiders_until(a, lambda: a.health < had, 80, "it does not strike")
    assert a.health == had - 12.0, (a.health, had)
    assert ("entity_event", ravager.id, 4) in a.entity_log[log:]
    assert [s[3:] for s in a.sounds[heard:] if s[0] == mc.SOUND["kEntityRavagerAttack"]] == [(1.0, 1.0)], a.sounds[heard:]
    base = lambda: float(_entity_tag(a, one, SPEED_BASE).rstrip("d"))       # noqa: E731
    assert (_entity_tag(a, one, "AttackTick"), base()) == ("9", 0.0)
    step_game(a, 9)
    assert (_entity_tag(a, one, "AttackTick"), base()) == ("0", 0.0)
    step_game(a, 1)
    assert abs(base() - 0.035) < 1e-12, base()
    step_game(a, 1)
    assert abs(base() - (0.035 + 0.1 * (0.35 - 0.035))) < 1e-12, base()


@test()
def test_raiders_a_shield_stuns_a_ravager(srv: Server):
    """Ravager.blockedByItem: a shield that keeps its blow off stuns it, one time in two - it is told, and forty ticks later it is
    heard, gathers its breath for ten and roars, which hurts who is within four blocks by six; the two are pushed apart a little - and
    else throws its holder: by four blocks a tick over how far off they are, of which a tick of the stone leaves 0.546."""
    a = monster_start(srv)
    _, y, z = SPAWN
    one = "@e[type=ravager,limit=1]"
    run_command(a, "fill 0 -61 0 15 -61 15 stone")
    change_mode(a, "gamemode survival")
    run_command(a, "give @s shield[unbreakable={}]")
    hold(a, 0)
    # (Its speed is what it makes of it, so a pen holds it: a fence, over which they see each other, and she at that - and a wall
    # behind it, so that its middle is never further east than 11.03. Its blow reaches 0.778 further than its box: to 9.28.)
    run_command(a, "fill 9 -60 6 12 -60 10 oak_fence outline")
    run_command(a, "fill 10 -60 7 11 -60 9 air")
    run_command(a, "fill 12 -60 6 12 -58 10 stone")
    x = 9.05
    a.send("move_player_pos_rot", struct.pack(">dddffB", x, y, z, -90.0, 0.0, 1))       # (she looks east, where it is)
    settle(a)
    use(a, 1, -90.0, 0.0)
    collect(a)
    settle(a, ticks=10)
    ravager = _mob(a, "kRavager", f"summon ravager 11.0 {y} {z} {{{_hurt_by('Alice')}}}")
    blocked = lambda: mc.SOUND["kItemShieldBlock"] in [s[0] for s in a.sounds[heard:]]      # noqa: E731
    thrown, stunned = 0, False
    for blow in range(24):          # (all of them of one kind: once in eight million)
        heard, log = len(a.sounds), len(a.entity_log)
        a.own_velocity = None
        for _ in range(60):
            at = ravager.pos
            step_game(a, 1)
            if blocked():
                break
        assert blocked() and a.health == 20.0, (a.health, ravager.pos)
        if ("entity_event", ravager.id, 39) in a.entity_log[log:]:
            stunned = True
            assert mc.SOUND["kEntityRavagerStunned"] in [s[0] for s in a.sounds[heard:]], a.sounds[heard:]
            # ("defender.push(this)": as two that stand in each other push, a twentieth of a block a tick.)
            assert -0.05 < a.own_velocity[0] < -0.01, a.own_velocity
            break
        thrown += 1
        # (From where it stood, which she was told a tick or two ago. What she is told is what a tick of the stone has left of it:
        # over a block a tick, where a blow that is kept off throws nobody.)
        dx, dz = x - at[0], z - at[2]
        want = [v / (dx * dx + dz * dz) * 4.0 * 0.6 * 0.91 for v in (dx, dz)]
        assert abs(a.own_velocity[0] - want[0]) < 0.15 and abs(a.own_velocity[2] - want[1]) < 0.15, (a.own_velocity, want)
        assert _entity_tag(a, one, "StunTick") == "0"
    assert stunned, thrown
    assert _entity_tag(a, one, "StunTick") == "39"
    heard, log = len(a.sounds), len(a.entity_log)
    step_game(a, 38)
    assert (_entity_tag(a, one, "StunTick"), _entity_tag(a, one, "RoarTick")) == ("1", "0")
    assert mc.SOUND["kEntityRavagerRoar"] not in [s[0] for s in a.sounds[heard:]]
    step_game(a, 1)
    assert (_entity_tag(a, one, "StunTick"), _entity_tag(a, one, "RoarTick")) == ("0", "20")
    assert mc.SOUND["kEntityRavagerRoar"] in [s[0] for s in a.sounds[heard:]]
    a.send("player_action", varint(5) + mc.pack_block_pos(0, 0, 0) + b"\x00" + varint(0))       # (RELEASE_USE_ITEM: the shield is down)
    settle(a, ticks=4)
    step_game(a, 9)
    assert a.health == 20.0 and ("entity_event", ravager.id, 69) not in a.entity_log[log:], a.health
    step_game(a, 1)
    assert ("entity_event", ravager.id, 69) in a.entity_log[log:]
    assert a.health == 14.0 and a.damage_events[-1][:3] == (a.entity_id, mc.DAMAGE_TYPE["minecraft:mob_attack"], ravager.id), a.damage_events


@test()
def test_raiders_a_roar_hurts_who_is_no_illager(srv: Server):
    """Ravager.roar, of one whose tag says that it is about to: a cow within four blocks of its box is hurt by six and thrown, a
    vindicator is thrown and not hurt - but a witch, a raider that is no illager, is both -, another ravager neither, nor a cow that is
    further off; an armor stand is thrown where the game rule mob_griefing says so, and else let be. (A player is thrown by her own
    client, which is told that it roared: entity event 69.)"""
    a = monster_start(srv)
    x, y, z = SPAWN[0] + 6, SPAWN[1], SPAWN[2]
    HARDY = '{id:"minecraft:max_health",base:40d}'
    stand = lambda kind, tag, dx, dz, more="": _mob(a, "k" + kind.capitalize(), f"summon {kind} {x + dx} {y} {z + dz} "       # noqa: E731
                                                    f'{{Tags:["{tag}"],OnGround:1b,Health:40f,attributes:[{NO_SPEED_ATTRIBUTE},{HARDY}]{more}}}')
    near, far = stand("cow", "near", 3, 0), stand("cow", "far", 8, 0)
    # (A ravager makes its own speed of what it is about: that one stands because it has struck.)
    friend, other = stand("vindicator", "friend", 0, 3), stand("ravager", "other", 0, -3.5, ",AttackTick:100")
    witch = stand("witch", "witch", 3, 3)
    a_stand = lambda: _mob(a, "kArmorStand", f"summon armor_stand {x + 3} {y} {z - 3}")       # noqa: E731
    wood = a_stand()
    step_game(a, 3)
    ravager = _mob(a, "kRavager", f'summon ravager {x} {y} {z} {{Tags:["it"],RoarTick:13}}')
    log = len(a.entity_log)
    them = (near, far, friend, other, witch, wood)
    stood = {e.id: e.pos for e in them}
    step_game(a, 2)
    health = lambda: [float(_entity_tag(a, f"@e[tag={tag},limit=1]", "Health").rstrip("f")) for tag in ("near", "far", "friend", "other", "witch")]       # noqa: E731
    assert health() == [40.0] * 5 and _entity_tag(a, "@e[tag=it,limit=1]", "RoarTick") == "11"
    step_game(a, 1)
    assert health() == [34.0, 40.0, 40.0, 40.0, 34.0], health()
    assert ("entity_event", ravager.id, 69) in a.entity_log[log:]
    # (4 / 3 blocks a tick, and what the air and the ground leave of it: over a block by the third.)
    step_game(a, 3)
    went = lambda e: math.hypot(e.pos[0] - stood[e.id][0], e.pos[2] - stood[e.id][2])       # noqa: E731
    assert min(went(near), went(friend)) > 1.0 and min(went(witch), went(wood)) > 0.5 and max(went(far), went(other)) < 0.1, [went(e) for e in them]
    assert near.pos[0] > stood[near.id][0] and friend.pos[2] > stood[friend.id][2]

    # ---- ...and where a mob may not grieve
    _raiders_gone(a)
    run_command(a, "gamerule minecraft:mob_griefing false")
    near, wood = stand("cow", "near", 3, 0), a_stand()
    step_game(a, 3)
    ravager, log = _mob(a, "kRavager", f"summon ravager {x} {y} {z} {{RoarTick:12}}"), len(a.entity_log)
    stood = {e.id: e.pos for e in (near, wood)}
    step_game(a, 5)
    assert ("entity_event", ravager.id, 69) in a.entity_log[log:]
    assert went(near) > 1.0 and went(wood) < 0.1, (went(near), went(wood))


@test()
def test_raiders_a_ravager_goes_through_leaves(srv: Server):
    """Ravager.aiStep: leaves are no obstacle to its way (its malus of them is nought), and where it runs into some it breaks all that
    its box, a fifth of a block wider, is in. The game rule mob_griefing says whether: without it they stand, and it before them."""
    a = monster_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    wall = f"fill {x + 4} {y} {z - 7} {x + 4} {y + 3} {z + 7} "
    LEAVES = "oak_leaves[persistent=true]"
    change_mode(a, "gamemode survival")
    run_command(a, "gamerule minecraft:mob_griefing false")
    run_command(a, wall + LEAVES)
    ravager = _mob(a, "kRavager", f"summon ravager {x + 8.5} {y} {z + 0.5} {{{_hurt_by('Alice')}}}")
    assert not step_game(a, 80) and x + 5.9 < ravager.pos[0] < x + 6.5, ravager.pos
    # ---- ...and it may: it is at them, so its next step takes what is before it.
    run_command(a, "gamerule minecraft:mob_griefing true")
    broke = {}
    for _ in range(40):
        broke.update(step_game(a, 1))
        if broke:
            break
    assert broke and set(broke.values()) == {AIR} and {at[0] for at in broke} == {x + 4}, broke
    # (As high as its box is with a fifth of a block over it, 2.4: three; as wide, 2.35 blocks: three, or four of who stands so.)
    assert {at[1] for at in broke} == {y, y + 1, y + 2} and len(broke) in (9, 12), broke
    _raiders_until(a, lambda: a.health < 20.0, 60, "it does not come through")


@test()
def test_raiders_a_ravager_breaks_crops(srv: Server):
    """CropBlock.entityInside, PitcherCropBlock.entityInside: whatever grows where a ravager's box is breaks and leaves what it leaves -
    of a ravager alone, of one that is alive, and where the game rule mob_griefing says so."""
    a = monster_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    x += 6
    cells = {(x + dx, y, z + dz) for dx in (-1, 0, 1) for dz in (-1, 0, 1)}
    run_command(a, f"fill {x - 2} {y - 1} {z - 2} {x + 2} {y - 1} {z + 2} farmland[moisture=7]")

    def plant(what: str) -> None:
        run_command(a, f"fill {x - 2} {y} {z - 2} {x + 2} {y} {z + 2} {what}")

    def steps_in(kind: str, gone: bool = True) -> dict:
        run_command(a, f"summon {kind} {x + 0.5} {y} {z + 0.5} {{{NO_SPEED}}}")
        got = step_game(a, 2)
        if gone:
            _raiders_gone(a)
        return got

    plant("wheat[age=7]")
    assert not steps_in("cow")
    run_command(a, "gamerule minecraft:mob_griefing false")
    assert not steps_in("ravager", gone=False)
    # (One that is dying - for twenty ticks it lies there - no block is told of.)
    run_command(a, "kill @e[type=ravager]")
    run_command(a, "gamerule minecraft:mob_griefing true")
    assert not step_game(a, 8) and len(of_type(a, "kRavager")) == 1
    _raiders_gone(a)
    got = steps_in("ravager", gone=False)
    # (Its box is 1.95 wide: in nine cells, and in none of the sixteen about them.)
    assert set(got) == cells and set(got.values()) == {AIR}, got
    # (Each leaves its wheat - one or more, and near each other they lie as one.)
    lie = [e.data[mc.ITEM_DATA["kItem"]][1] for e in of_type(a, "kItem").values()]
    assert sum(stack[1] for stack in lie if stack[0] == I["kWheat"]) == 9, lie
    _raiders_gone(a)
    plant("air")
    run_command(a, f"setblock {x} {y} {z} pitcher_crop[age=4,half=lower]")
    run_command(a, f"setblock {x} {y + 1} {z} pitcher_crop[age=4,half=upper]")
    got = steps_in("ravager")
    assert got == {(x, y, z): AIR, (x, y + 1, z): AIR}, got


@test()
def test_raiders_a_ravager_jumps_at_a_wall(srv: Server):
    """Ravager.aiStep: one that runs into something that is no leaves, and stands, jumps - but only where the game rule mob_griefing lets
    it break what is in its way."""
    a = monster_start(srv)
    x, y, z = SPAWN
    run_command(a, f"fill {math.floor(x) + 3} -60 0 {math.floor(x) + 3} -57 15 stone")
    for griefs in ("false", "true"):
        run_command(a, f"gamerule minecraft:mob_griefing {griefs}")
        # (Its side is 1.2 from the wall: it is there in its second tick, the first in which it stands on something.)
        ravager = _mob(a, "kRavager", f"summon ravager {x + 5.7} {y} {z} {{Motion:[-0.8d,0.0d,0.0d]}}")
        high = 0.0
        for _ in range(8):
            step_game(a, 1)
            high = max(high, ravager.pos[1] - y)
        assert (high > 0.4) == (griefs == "true") and (griefs == "true" or high < 0.01), (griefs, high)
        _raiders_gone(a)


@test()
def test_raiders_an_illager_lets_a_child_be(srv: Server):
    """AbstractIllager.canAttack, and what a ravager is after of the villagers (Ravager.registerGoals): a villager's child is let be, and
    a grown one gone for, though it stands behind the child."""
    a = monster_start(srv)
    x, y, z = SPAWN
    for kind, goal in (("vindicator", "MeleeAttackGoal"), ("ravager", "MeleeAttackGoal"), ("pillager", "RangedCrossbowAttackGoal")):
        run_command(a, f"summon villager {x + 7} {y} {z} {{NoAI:1b,Age:-24000}}")
        # (An illager stands. What a ravager makes of its speed is its own.)
        illager = _mob(a, "k" + kind.capitalize(), f"summon {kind} {x + 3} {y} {z} "
                                                   f'{{{NO_SPEED},equipment:{{mainhand:{{id:"minecraft:crossbow"}}}}}}')
        # (One look in five, every other tick: that none of fifty would have found it is once in 70,000.)
        step_game(a, 100)
        assert goal not in _running(a, illager), (kind, _running(a, illager))
        run_command(a, f"summon villager {x + 9} {y} {z} {{NoAI:1b}}")
        _raiders_until(a, lambda: goal in _running(a, illager), 200, f"a {kind} lets a grown villager be")
        _raiders_gone(a)


@test()
def test_raiders_a_raider_that_rides_leaves_a_ravager_its_mind(srv: Server):
    """Ravager.updateControlFlags: whoever steers a mob takes it its way - its goals that would go or look stop -, but a raider on a
    ravager does not: that one goes for its target with a vindicator on it, and stands with a zombie."""
    a = monster_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    for rider, goes in (("vindicator", True), ("zombie", False)):
        ravager = _mob(a, "kRavager", f"summon ravager {x + 9} {y} {z} {{{_hurt_by('Alice')},"
                                      f'Passengers:[{{id:"minecraft:{rider}",NoAI:1b}}]}}')
        assert len(ravager.passengers) == 1
        step_game(a, 14)
        assert ("MeleeAttackGoal" in _running(a, ravager)) == goes, (rider, _running(a, ravager))
        _raiders_gone(a)


@test()
def test_raiders_a_pillager_shoots_its_crossbow(srv: Server):
    """A pillager is made with a crossbow (Pillager.finalizeSpawn). One that is after a player who is in reach stands, is seen to load
    for twenty-five ticks (IS_CHARGING_CROSSBOW), waits a second or two and shoots an arrow of its own, 1.6 blocks a tick fast -
    and begins to load again."""
    a = monster_start(srv)
    x, y, z = SPAWN
    CHARGING = mc._constants("entities.hpp", "pillager")["kIsChargingCrossbow"]
    pillager = _mob(a, "kPillager", f"summon pillager {x + 5} {y} {z}")
    assert pillager.equipment[MAINHAND][:2] == (I["kCrossbow"], 1), pillager.equipment
    assert [_entity_tag(a, "@e[type=pillager,limit=1]", key) for key in ("CanJoinRaid", "CanPickUpLoot", "Inventory")] == ["1b", "1b", "[]"]
    _raiders_gone(a)

    change_mode(a, "gamemode survival")
    pillager = _mob(a, "kPillager", f"summon pillager {x + 5} {y} {z} {{{NO_SPEED},{_hurt_by('Alice')},"
                                    'equipment:{mainhand:{id:"minecraft:crossbow"}}}')
    loads = lambda: pillager.data.get(CHARGING, (0, False))[1]      # noqa: E731
    _raiders_until(a, loads, 60, "it does not load")
    assert _raiders_until(a, lambda: not loads(), 40, "it is never through") == 25
    assert not of_type(a, "kArrow")
    heard = len(a.sounds)
    waited = _raiders_until(a, lambda: of_type(a, "kArrow"), 60, "it does not shoot")
    assert 20 <= waited <= 41, waited
    (arrow,) = of_type(a, "kArrow").values()
    assert arrow.object_data == pillager.id and arrow.velocity[0] < 0, (arrow.object_data, arrow.velocity)
    # (Off by up to 6 x 0.0172275 of it on each axis, normal as the game is: RangedAttackMob.rangedAttackUncertainty, 14 - 2 * 4.)
    assert abs(math.dist(arrow.velocity, (0, 0, 0)) - 1.6) < 0.5, arrow.velocity
    assert mc.SOUND["kItemCrossbowShoot"] in [s[0] for s in a.sounds[heard:]], a.sounds[heard:]
    _raiders_until(a, loads, 40, "it does not load again")


@test()
def test_raiders_a_pillager_takes_up_a_banner_alone(srv: Server):
    """Pillager.pickUpItem: of what lies about it - it always may take things up, once it was loaded - a banner, as any mob would, into
    a hand that is empty, and nothing else. What it carries is what its tag says: five stacks, put together as a chest's are, and none larger. (One of
    them has a name of its own: what it holds of that it gives back as the server stops, which a debug build asks.)"""
    a = monster_start(srv)
    x, y, z = SPAWN
    one = "@e[type=pillager,limit=1]"
    stacks = ",".join('{id:"minecraft:%s",count:%d}' % s for s in (("arrow", 40), ("arrow", 40), ("dirt", 99), ("sand", 1), ("clay", 1)))
    stacks = '{id:"minecraft:stone",count:1,components:{"minecraft:custom_name":"Rock"}},' + stacks
    pillager = _mob(a, "kPillager", f"summon pillager {x + 6} {y} {z} {{{NO_SPEED},CanPickUpLoot:0b,Inventory:[{stacks}]}}")
    assert _entity_tag(a, one, "CanPickUpLoot") == "1b" and MAINHAND not in pillager.equipment
    got = [_entity_tag(a, one, f"Inventory[{i}].{key}").strip('"') for i in range(5) for key in ("id", "count")]
    assert got == ["minecraft:stone", "1", "minecraft:arrow", "64", "minecraft:arrow", "16", "minecraft:dirt", "64", "minecraft:sand", "1"], got
    run_command(a, f'summon item {x + 6} {y} {z} {{Item:{{id:"minecraft:diamond_sword"}}}}')
    step_game(a, 20)
    assert MAINHAND not in pillager.equipment and len(items_of(a, "kDiamondSword")) == 1, pillager.equipment
    run_command(a, f'summon item {x + 6} {y} {z} {{Item:{{id:"minecraft:blue_banner"}}}}')
    step_game(a, 20)
    assert pillager.equipment[MAINHAND][:2] == (I["kBlueBanner"], 1), pillager.equipment
    assert len(items_of(a, "kDiamondSword")) == 1 and not items_of(a, "kBlueBanner")
