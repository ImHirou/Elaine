# SPDX-License-Identifier: GPL-3.0-or-later
# What the mobs that were there first had left open: a brown mooshroom's flower, a blaze whose charge burns, a frost that a
# fire ends.


@test()
def a_brown_mooshroom_is_fed_a_flower():
    """A flower on a brown mooshroom is eaten, with four sparks about it, and its next stew does what that flower does
    (MushroomCow.mobInteract, getEffectsFromItemStack); the stew after that is a plain one. A second flower before that is
    left in the hand, in smoke; a red one, a young one and a stick get nothing of it. What it was fed is in its tag
    (`stew_effects`), is read of one, and is there when the server starts again."""
    FIRE = '[{duration: 60, id: "minecraft:fire_resistance"}]'
    world = tempfile.mkdtemp(prefix="world-moo-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = wet_start(srv)
        x, y, z = SPAWN[0] + 3, SPAWN[1], SPAWN[2]
        moo = _mob(a, "kMooshroom", f'summon mooshroom {x} {y} {z} {{{NO_SPEED},Type:"brown",PersistenceRequired:1b,Tags:["moo"]}}')
        red = _mob(a, "kMooshroom", f'summon mooshroom {x} {y} {z + 1.5} {{{NO_SPEED},Tags:["red"]}}')
        calf = _mob(a, "kMooshroom", f'summon mooshroom {x} {y} {z - 1.5} {{{NO_SPEED},Type:"brown",Age:-24000,Tags:["calf"]}}')
        change_mode(a, "gamemode survival")
        tag = lambda who: _entity_tag(a, f"@e[tag={who},limit=1]", "stew_effects")
        in_hand = lambda: server_menu(a)[36]
        run_command(a, "give @s allium 4")
        hold(a, 0)

        def used(on) -> tuple:
            """What a click on it shows of it: its particles, how many, and its sounds."""
            shown, heard = len(a.particles), len(a.sounds)
            _use_on(a, on, None)
            return ([(p[0], p[2], p[3], p[4]) for p in a.particles[shown:]],
                    [s[0] for s in a.sounds[heard:] if s[0] in MOO_SOUNDS])

        MOO_SOUNDS = {mc.SOUND[k] for k in ("kEntityMooshroomEat", "kEntityMooshroomMilk", "kEntityMooshroomSuspiciousMilk")}
        about = ((0.5, 0.0, 0.5), (0.0, struct.unpack(">f", struct.pack(">f", 0.2))[0], 0.0))
        for other in (red, calf):
            assert used(other) == ([], []), "it is no brown one, or no grown one"
        assert in_hand() == (I["kAllium"], 4, {})
        assert used(moo) == ([(mc.PARTICLE["kEffect"], *about, 4)], [mc.SOUND["kEntityMooshroomEat"]])
        assert in_hand() == (I["kAllium"], 3, {}) and tag("moo") == FIRE, (in_hand(), tag("moo"))
        assert used(moo) == ([(mc.PARTICLE["kSmoke"], *about, 2)], [])
        assert in_hand() == (I["kAllium"], 3, {}), "it was full: the flower stays"
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)

        srv = Server(EXE, world=world)
        a = wet_start(srv)
        assert tag("moo") == FIRE, "its chunk was read again"
        (moo,) = [e for e in of_type(a, "kMooshroom").values() if abs(e.spawned[0][2] - z) < 1]
        run_command(a, "clear @s")      # (she is the survivor she was)
        run_command(a, "give @s bowl")
        hold(a, 0)
        assert used(moo) == ([], [mc.SOUND["kEntityMooshroomSuspiciousMilk"]])
        assert in_hand() == (I["kSuspiciousStew"], 1, {"kSuspiciousStewEffects": [(mc.EFFECT["kFireResistance"], 60)]}), in_hand()
        run_command(a, "clear @s")
        run_command(a, "give @s bowl")
        assert used(moo) == ([], [mc.SOUND["kEntityMooshroomMilk"]])
        assert in_hand() == (I["kMushroomStew"], 1, {}), in_hand()
        # A tag's: an effect with no duration has 160 ticks, which is not written.
        change_mode(a, "gamemode creative")
        _mob(a, "kMooshroom", f'summon mooshroom {x} {y} {z + 6} {{{NO_SPEED},Type:"brown",Tags:["told"],'
                              'stew_effects:[{id:"blindness"},{id:"minecraft:wither",duration:140}]}')
        assert tag("told") == '[{id: "minecraft:blindness"}, {duration: 140, id: "minecraft:wither"}]', tag("told")
        # One that is no effect is left out, the rest is there (ListCodec's partial value) - and what is no list is nothing.
        for i, (said, fed) in enumerate((('[{id:"nope"},{id:"wither"}]', '[{id: "minecraft:wither"}]'), ('[{id:"nope"}]', "[]"), ('"wither"', None))):
            _mob(a, "kMooshroom", f'summon mooshroom {x} {y} {z + 7 + i} {{{NO_SPEED},Type:"brown",Tags:["part{i}"],stew_effects:{said}}}')
            got = run_command(a, f"data get entity @e[tag=part{i},limit=1] stew_effects")["said"][0]
            assert (tag(f"part{i}") if got.get("translate") == "commands.data.entity.query" else None) == fed, (said, got)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def a_charged_blaze_melts_what_it_is_in(srv: Server):
    """A blaze is on fire while it is charged (Blaze.isOnFire): powder snow it is in goes - not where mobs may change nothing
    (mob_griefing) -, two blocks of it in one tick where it is in both, and a cauldron of water loses a level with every tick it is
    in it, whatever that rule says. One that is after nobody takes nothing of either, and nor does one that is dying."""
    a = monster_start(srv)
    x, y, z = math.floor(SPAWN[0]), int(SPAWN[1]), math.floor(SPAWN[2])
    B = mc.BLOCK

    def left(dx: int, block: str, after: str, at: float) -> list:
        """The states of the block at `dx` in the three ticks after a blaze is put in it."""
        place = (x + dx, y, z)
        run_command(a, f"setblock {x + dx} {y} {z} {block}")
        run_command(a, f"summon blaze {x + dx}.5 {y + at} {z}.5 {{{NO_SPEED}{after}}}")
        seen = [step_game(a, 1).get(place) for _ in range(3)]
        run_command(a, "kill @e[type=blaze]")
        step_game(a, 21)
        run_command(a, f"setblock {x + dx} {y} {z} air")
        return [s for s in seen if s is not None]

    hunts = "," + _hurt_by("Alice")
    assert left(8, "water_cauldron[level=3]", "", 0.25) == [], "it is after nobody, and does not burn"
    assert left(8, "powder_snow", "", 0) == []
    change_mode(a, "gamemode survival")
    for effect in ("resistance 1000 4", "fire_resistance 1000 0"):
        run_command(a, f"effect give @s {effect} true")
    # (It rises as it hunts, to 0.44 of a block in three ticks: under the 9/16 a last level stands. It is charged with its first
    # tick - and with its second at the latest.)
    levels = left(8, "water_cauldron[level=3]", hunts, 0.25)
    assert len(levels) >= 2 and levels == [B["kWaterCauldron"] + 1, B["kWaterCauldron"], B["kCauldron"]][:len(levels)], levels
    assert left(8, "powder_snow", hunts, 0) == [AIR]
    # Two of it, one over the other: both in one tick.
    column = [(x + 8, y, z), (x + 8, y + 1, z)]
    run_command(a, f"fill {x + 8} {y} {z} {x + 8} {y + 1} {z} powder_snow")
    run_command(a, f"summon blaze {x + 8}.5 {y} {z}.5 {{{NO_SPEED}{hunts}}}")
    both = [[seen.get(place) for place in column] for seen in (step_game(a, 1) for _ in range(3))]
    assert [states for states in both if states != [None, None]] == [[AIR, AIR]], both
    # One that dies charged, over a cauldron it is put into then.
    run_command(a, f"setblock {x + 8} {y} {z} water_cauldron[level=3]")
    run_command(a, "damage @e[type=blaze,limit=1] 1000")
    run_command(a, f"tp @e[type=blaze] {x + 8}.5 {y + 0.25} {z}.5")
    assert [step_game(a, 1).get(column[0]) for _ in range(5)] == [None] * 5, "it is dead"
    step_game(a, 21)
    run_command(a, f"setblock {x + 8} {y} {z} air")
    _rule(a, "mob_griefing", "false")
    assert left(8, "powder_snow", hunts, 0) == [], "mobs may change nothing"
    assert left(8, "water_cauldron[level=1]", hunts, 0.25) == [B["kCauldron"]], "a cauldron asks no rule"


@test()
def a_frost_that_a_fire_ends_is_heard(srv: Server):
    """What is freezing and comes into a fire hisses as the fire ends that (Entity.applyEffectsFromBlocks: "wasFreezing &&
    !isFreezing()") - once; what was not freezing is lit without a sound. A boat and a cart as well."""
    a = wet_start(srv)
    x, y, z = math.floor(SPAWN[0]), int(SPAWN[1]), math.floor(SPAWN[2])
    hiss = mc.SOUND["kEntityGenericExtinguishFire"]
    run_command(a, f"setblock {x + 6} {y - 1} {z} netherrack")
    run_command(a, f"setblock {x + 6} {y} {z} fire")
    for kind, name, frost, hisses in ((kind, name, *of) for of in (("", 0), (",TicksFrozen:40", 1))
                                      for kind, name in (("kPig", "pig"), ("kOakBoat", "oak_boat"), ("kMinecart", "minecart"))):
        burnt = _mob(a, kind, f"summon {name} {x + 6}.5 {y} {z}.5 {{{NO_SPEED if name == 'pig' else 'Silent:0b'}{frost}}}")
        heard = len(a.sounds)
        step_game(a, 3)
        assert [s[0] for s in a.sounds[heard:]].count(hiss) == hisses, (name, frost, a.sounds[heard:])
        assert burnt.data.get(mc.DATA["kTicksFrozen"], (0, 0))[1] == 0
        run_command(a, f"kill @e[type={name}]")
        step_game(a, 21)
