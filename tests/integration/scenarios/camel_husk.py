# SPDX-License-Identifier: GPL-3.0-or-later
# The camel husk (net.minecraft.world.entity.animal.camel.CamelHusk; server/mobs/mob_camel.cpp): a camel in all it does, but for what it
# eats, that it has no young, and that a husk steers it. (Its fall, its dash, its saddle and who gets on it: the scenarios of a camel.)


@test()
def test_camel_husk_thinks_as_a_camel(srv: Server):
    """CamelHusk makes the Brain of a camel (Camel.makeBrain): the same activities, the same memories. What it is tempted by is its own,
    #camel_husk_food - a rabbit's foot -, and a cactus, which a camel comes for, is nothing to it."""
    a = camel_start(srv)
    x, y, z = SPAWN
    stands = f"OnGround:1b,LastPoseTick:{_game_time(a) - 60}L"
    husk = _mob(a, "kCamelHusk", f"summon camel_husk {x + 7} {y} {z - 2} {{{stands}}}")
    camel = _mob(a, "kCamel", f"summon camel {x + 7} {y} {z + 2} {{{stands}}}")
    step_game(a, 25)
    its, a_camels = _brain(a, husk), _brain(a, camel)
    assert its["activities"] == a_camels["activities"] == ["core", "idle"], (its, a_camels)
    keys = [[line.partition(": ")[0] for line in told["memories"]] for told in (its, a_camels)]
    assert keys[0] == keys[1] and "tempting_player" in keys[0], keys
    assert (its["health"], its["max_health"]) == (a_camels["health"], a_camels["max_health"]) == (32.0, 32.0), (its, a_camels)

    give(a, 36, I["kCactus"])
    give(a, 37, I["kRabbitFoot"])
    hold(a, 0)
    assert _until(a, lambda: _does(a, camel, "FollowTemptation"), 60) is not None, _brain(a, camel)
    step_game(a, 25)        # (its sensor has its turn every twenty ticks)
    assert _memories(a, husk)["tempting_player"] == "-" and not _does(a, husk, "FollowTemptation"), _brain(a, husk)
    # (Another, for that one has strolled where it liked: ten blocks are as far as it is tempted from.)
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    hold(a, 1)
    husk = _mob(a, "kCamelHusk", f"summon camel_husk {x + 7} {y} {z} {{{stands}}}")
    assert _until(a, lambda: _does(a, husk, "FollowTemptation"), 60) is not None, _brain(a, husk)
    assert _until(a, lambda: _flat_distance(husk, x, z) < 4.0, 200) is not None, husk.pos


@test()
def test_camel_husk_is_fed_and_has_no_young(srv: Server):
    """Camel.handleEating, of one that can neither fall in love (canFallInLove) nor grow (canBeABaby: "return false"): its food mends it by
    two points, and of one that is whole nothing is taken - no hearts either way. Two whose tags have them in love make nothing of
    it (canMate), and its own egg on it makes nothing (getBreedOffspring: null) and is not used: the hand is as an empty one, and has
    who it is sit on it."""
    a = camel_start(srv)
    x, y, z = SPAWN
    stands = f"OnGround:1b,LastPoseTick:{_game_time(a) - 60}L,{NO_SPEED}"
    plain = _mob(a, "kCamelHusk", f'summon camel_husk {x} {y} {z + 3} {{{stands},Tags:["plain"]}}')
    well = _mob(a, "kCamelHusk", f"summon camel_husk {x + 2.5} {y} {z} {{{stands},InLove:600}}")
    hurt = _mob(a, "kCamelHusk", f'summon camel_husk {x - 2.5} {y} {z} {{{stands},InLove:600,Health:20.0f,Tags:["hurt"]}}')
    change_mode(a, "gamemode survival")
    run_command(a, "give @s rabbit_foot 5")
    hold(a, 0)
    left = lambda: _entity_tag(a, "@s", "SelectedItem.count")       # noqa: E731

    def fed(e) -> tuple:
        del a.sounds[:]
        mark = len(a.entity_log)
        a.send("interact", mc.interact(e.id))
        settle(a)
        return left(), [s[0] for s in a.sounds].count(mc.SOUND["kEntityCamelHuskEat"]), ("entity_event", e.id, 18) in a.entity_log[mark:]

    assert fed(plain) == ("5", 0, False) and _entity_tag(a, "@e[tag=plain,limit=1]", "InLove") == "0", "a whole one takes nothing"
    assert fed(well) == ("5", 0, False)
    assert fed(hurt) == ("4", 1, False)
    assert _entity_tag(a, "@e[tag=hurt,limit=1]", "Health") == "22.0f"
    run_command(a, "clear @s")
    # (Two camels as near would be through with it in a hundred and nine ticks: AnimalMakeLove.)
    for _ in range(12):
        step_game(a, 10)
        assert not any(_does(a, e, "AnimalMakeLove") for e in (well, hurt)), (_brain(a, well), _brain(a, hurt))
    assert len(of_type(a, "kCamelHusk")) == 3 and not of_type(a, "kCamel")

    run_command(a, "give @s camel_husk_spawn_egg 2")
    assert gets_on(a, well), a.rides()
    assert len(of_type(a, "kCamelHusk")) == 3 and not of_type(a, "kCamel") and left() == "2", left()


@test()
def test_camel_husk_swims(srv: Server):
    """Its Brain has it swim (Swim): in three blocks of water it keeps its head up, where a body that nothing moves goes to the bottom."""
    a = brain_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    run_command(a, f"fill {x + 1} {y - 3} {z - 3} {x + 7} {y - 1} {z + 3} water")
    step_game(a, 120)
    husk = _mob(a, "kCamelHusk", f"summon camel_husk {x + 4.5} {y - 2.9} {z + 0.5} {{LastPoseTick:{_game_time(a) - 60}L}}")
    assert _until(a, lambda: husk.pos[1] > y - 1.3, 160) is not None, husk.pos
    assert _does(a, husk, "Swim"), _brain(a, husk)
    for _ in range(8):      # (...and there it stays, or goes ashore)
        step_game(a, 5)
        assert husk.pos[1] > y - 1.6, husk.pos


@test()
def test_camel_husk_carries_a_husk_and_its_spear(srv: Server):
    """A husk with a spear on a camel husk (Husk.finalizeSpawn makes such a pair): where the husk would go the camel husk goes, at four times
    its pace (CamelHusk.chargeSpeedModifier) - 0.28 blocks a tick, where of itself it goes 0.11 at the most, led by its food -, and the
    husk's spear hurts whom they come at. As long as it sits there no blow has the camel husk panic (isMobControlled); once nobody
    does, the next one has."""
    a = camel_start(srv)
    x, y, z = SPAWN
    # (Stone as far as it may get: on grass it grazes, one tick in three hundred, and neither thinks nor panics for fifty.)
    run_command(a, f"fill {math.floor(x) - 24} {math.floor(y) - 1} {math.floor(z) - 24} {math.floor(x) + 28} {math.floor(y) - 1} {math.floor(z) + 24} stone")
    change_mode(a, "gamemode survival")
    who = f'{{id:"minecraft:husk",Tags:["rider"],{SPEAR},{_hurt_by("Alice")}}}'
    back = '{id:"minecraft:parched",Tags:["rider"],NoAI:1b}'
    mount = _mob(a, "kCamelHusk", f'summon camel_husk {x + 12} {y} {z} {{OnGround:1b,LastPoseTick:{_game_time(a) - 60}L,Tags:["mount"],Passengers:[{who},{back}]}}')
    (husk,), (parched,) = (of_type(a, kind).values() for kind in ("kHusk", "kParched"))
    assert mount.passengers == [husk.id, parched.id]
    ways, fastest, had, told = [mount.pos], 0.0, a.health, len(a.damage_events)
    for _ in range(200):
        step_game(a, 1)
        ways.append(mount.pos)
        # (Over six ticks: where it is is told every third.)
        fastest = max(fastest, math.dist(ways[-1], ways[max(0, len(ways) - 7)]))
        if a.health < had:
            break
    assert a.health < had, (mount.pos, husk.data, _running(a, husk))
    assert a.damage_events[told][:4] == (a.entity_id, mc.DAMAGE_TYPE["minecraft:spear"], husk.id, husk.id), a.damage_events[told:]
    assert had - a.health > 3.0, (had, a.health)        # (its own three, and what its mount's speed is worth)
    assert 1.2 < fastest < 1.8, fastest                 # (six ticks at 0.28: 1.68)
    assert _spears_uses(husk) and mount.passengers == [husk.id, parched.id]

    # Blows, with them on it and without.
    change_mode(a, "gamemode creative")
    blow = lambda: run_command(a, "damage @e[tag=mount,limit=1] 1 minecraft:player_attack by @s")["said"][0]["translate"]     # noqa: E731
    step_game(a, 25)
    assert blow() == "commands.damage.success"
    felt = False
    for _ in range(45):
        step_game(a, 1)
        felt = felt or _memories(a, mount)["hurt_by"] != "-"
        assert not _does(a, mount, "CamelPanic") and _memories(a, mount)["is_panicking"] == "-", _brain(a, mount)
    assert felt, "its sensor has told it of the blow"
    run_command(a, "kill @e[tag=rider]")
    step_game(a, 45)
    assert mount.passengers == [], mount.passengers
    assert blow() == "commands.damage.success"
    assert _until(a, lambda: _does(a, mount, "CamelPanic"), 30) is not None, _brain(a, mount)
