# SPDX-License-Identifier: GPL-3.0-or-later
# What 26.4 made otherwise of the mobs there were: the way that a command turns one, who is silent, whose sound a saddle's is, what
# shears leave on, and a sulfur cube that is lit. (The frostbite and who becomes one: frostbite.py; the ice about a cube: items264.py.)


@test()
def a_mob_that_a_command_turns_stays_so_for_a_tick(srv: Server):
    """Mob.forceSetRotation, LookAt.perform: "disableLookControlThisTick()", by which neither its LookControl nor its MoveControl turns it
    in the tick that follows. A zombie that walks to somebody goes on the way it was turned for one tick, and turns back in the next."""
    a = monster_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    run_command(a, "effect give @s resistance 1000 4 true")
    _mob(a, "kZombie", f"summon zombie {x + 14} {y} {z} {{{_hurt_by('Alice')},Tags:[t]}}")
    yaw = lambda: float(_entity_tag(a, "@e[tag=t,limit=1]", "Rotation[0]").rstrip("f"))        # noqa: E731
    off = lambda want: abs((yaw() - want + 180.0) % 360.0 - 180.0)                              # noqa: E731
    assert _until(a, lambda: off(90.0) < 5.0, 40) is not None, yaw()                            # (she is west of it)
    for line in ("rotate @e[tag=t,limit=1] -90 0", f"rotate @e[tag=t,limit=1] facing {x + 40} {y} {z}"):
        run_command(a, line)
        step_game(a, 1)
        assert off(-90.0) < 5.0, (line, yaw())
        step_game(a, 3)
        assert off(90.0) < 45.0, (line, yaw())


@test()
def a_silent_young_one_is_locked_unheard(srv: Server):
    """AgeableMob.setAgeLocked's sound is not heard of a mob that is silent (26.3: of any)."""
    a = wet_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode creative")
    for silent in (False, True):
        calf = _mob(a, "kCow", f"summon cow {x + 2} {y} {z} {{NoAI:1b,Age:-24000,Tags:[c]{',Silent:1b' if silent else ''}}}")
        mark = len(a.sounds) + len(a.entity_sounds)
        _use_on(a, calf, I["kGoldenDandelion"])
        assert _entity_tag(a, "@e[tag=c,limit=1]", "AgeLocked") == "1b"
        assert (len(a.sounds) + len(a.entity_sounds) == mark) == silent, (silent, a.sounds, a.entity_sounds)
        run_command(a, "kill @e[type=cow]")
        step_game(a, 21)


@test()
def a_saddle_with_a_sound_of_its_own_is_heard_by_that(srv: Server):
    """LivingEntity.getEquipSound: the sound of whoever is saddled (Saddleable.getSaddleEquipSound) is that of a saddle that says
    nothing else (Saddleable.DEFAULT_EQUIP_SOUND: ENTITY_HORSE_SADDLE); one that names another is heard by its own."""
    a = wet_start(srv)
    x, y, z = SPAWN
    for i, (kind, name, more, sound) in enumerate((("kPig", "pig", "", "kEntityPigSaddle"), ("kStrider", "strider", "", "kEntityStriderSaddle"),
                                                   ("kHorse", "horse", ",Tame:1b", "kEntityHorseSaddle"))):
        for equippable, want in (("", sound), ('[equippable={slot:"saddle",equip_sound:"minecraft:entity.bat.hurt"}]', "kEntityBatHurt")):
            _mob(a, kind, f"summon {name} {x + 2 + 3 * i} {y} {z} {{NoAI:1b,Tags:[s]{more}}}")
            step_game(a, 2)         # (nothing is heard of what it is given before its first tick: onEquipItem, firstTick)
            mark = len(a.sounds)
            run_command(a, f"item replace entity @e[tag=s,limit=1] saddle with saddle{equippable}")
            step_game(a, 1)
            heard = {s[0] for s in a.sounds[mark:]} & {mc.SOUND[k] for k in (sound, "kEntityHorseSaddle", "kEntityBatHurt")}
            assert heard == {mc.SOUND[want]}, (name, equippable, a.sounds[mark:])
            run_command(a, "kill @e[tag=s]")
            step_game(a, 21)


@test()
def shears_take_nothing_off_a_villager_nor_out_of_a_hand(srv: Server):
    """AbstractVillager.canShearEquipment: no. Mob.attemptToShearEquipment: of what is worn where it is worn - a helmet in a hand
    stays there."""
    a = wet_start(srv)
    x, y, z = SPAWN
    helmet = '{id:"minecraft:iron_helmet",components:{"minecraft:equippable":{slot:"head",can_be_sheared:1b}}}'
    head, hand = mc.EQUIPMENT_SLOT["kHead"], mc.EQUIPMENT_SLOT["kMainhand"]
    for kind, name, slot, taken in (("kVillager", "villager", "head", False), ("kWanderingTrader", "wandering_trader", "head", False),
                                    ("kZombie", "zombie", "mainhand", False), ("kZombie", "zombie", "head", True)):
        one = _mob(a, kind, f"summon {name} {x + 2} {y} {z} {{NoAI:1b,Tags:[s],equipment:{{{slot}:{helmet}}}}}")
        _use_on(a, one, I["kShears"])
        step_game(a, 1)
        at = head if slot == "head" else hand
        assert (at not in one.equipment or one.equipment[at] is None) == taken and bool(of_type(a, "kItem")) == taken, (name, slot, one.equipment)
        close_window(a) if a.window else None
        run_command(a, "kill @e[type=!player]")
        step_game(a, 21)


@test()
def a_sulfur_cube_that_is_lit_is_let_be(srv: Server):
    """One that is lit is not shorn (readyForShearing: "hasBodyItem() && !isPrimed()") and swallows nothing (equipItem), by a hand or a
    dispenser; what lights it is heard: the flint and steel as a player's, a fire charge as a block's."""
    a = _sulfur_start(srv)
    x, y, z = SPAWN
    for item, sound, source in (("kFlintAndSteel", "kItemFlintandsteelUse", 7), ("kFireCharge", "kItemFirechargeUse", 4)):
        cube = _sulfur(a, (x + 2.5, y, z), "tnt", "NoAI:1b,Size:1")
        mark = len(a.sounds)
        _use_on(a, cube, I[item])
        assert _sulfur_fuse(cube) >= 0 and [s[1] for s in a.sounds[mark:] if s[0] == mc.SOUND[sound]] == [source], a.sounds[mark:]
        for item_after in ("kShears", "kStone"):
            _use_on(a, cube, I[item_after])
            assert _sulfur_block(cube) == plain("kTnt") and not of_type(a, "kItem"), (item_after, cube.equipment)
        _sulfur_gone(a)


@test()
def a_shulker_cracks_the_brittle_ice_it_sits_on(srv: Server):
    """Shulker.tick, last of it: one that sits on the floor steps on brittle ice with every tick, though it takes no step - so the ice is
    an age older at once and again in twenty-four ticks. One that hangs under the ice, or sits on it by its side, does not."""
    a = wet_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    ice = mc.BLOCK["kBrittleIce"]
    for dx, face, at in ((3, 0, (0, 1, 0)), (6, 1, (0, -1, 0)), (9, 4, (1, 0, 0))):        # (AttachFace: down, up, west - where the ice is)
        block = (x + dx, y + 2, z)
        assert setblock(a, block, "brittle_ice").get(block) == ice
        _mob(a, "kShulker", f"summon shulker {block[0] + at[0] + 0.5} {block[1] + at[1]} {block[2] + at[2] + 0.5} {{AttachFace:{face}b,Tags:[s]}}")
        got = step_game(a, 2)
        assert got.get(block) == (ice + 1 if face == 0 else None), (face, got)
        got = step_game(a, 24)
        assert got.get(block) == (ice + 2 if face == 0 else None), (face, got)
        run_command(a, "kill @e[tag=s]")
        step_game(a, 21)


@test()
def a_silent_zombie_breaks_a_door_unheard(srv: Server):
    """BreakDoorGoal.tick, at the end of a door: "if (!mob.isSilent()) levelEvent(1021, ..)", and what is seen of it is not heard
    (playParticlesAndSoundDestroyBlock: 2014 in the place of 2001). The door's other half breaks as any block does."""
    a = monster_start(srv)
    run_command(a, "difficulty hard")
    (lower, lower_state), (upper, _) = _door_cell(a)
    change_mode(a, "gamemode survival")
    x, y, z = SPAWN
    _mob(a, "kZombie", f"summon zombie {x + 6} {y} {z} {{CanBreakDoors:1b,Silent:1b,{_hurt_by('Alice')}}}")
    events = len(a.level_events)
    assert _until(a, lambda: a.block_at(upper) == AIR, 320) is not None
    assert [e for e in a.level_events[events:] if e[0] != 1019] == [
        (DESTROY_BLOCK, lower, lower_state, False), (2014, upper, AIR, False)], a.level_events[events:]


@test()
def a_frostbite_comes_down_on_eggs_as_a_zombie_does(srv: Server):
    """TurtleEggBlock.fallOn: "if (!(entity instanceof Zombie)) destroyEgg(.., 3)": of forty that come down on eggs next to none breaks
    one, where of twice forty pigs a third do. (Who stands on eggs breaks one in a hundred ticks, zombie or not.)"""
    a = monster_start(srv)
    x, y, z = math.floor(SPAWN[0]) + 3, math.floor(SPAWN[1]), math.floor(SPAWN[2]) - 4
    for kind, least, most in (("frostbite", 0, 5), ("pig", 6, 80)):
        broken = 0
        for _ in range(2 if kind == "pig" else 1):
            run_command(a, f"fill {x} {y} {z} {x + 7} {y} {z + 4} turtle_egg[eggs=4]")
            _ask_all(a, [f"summon {kind} {x + i % 8 + 0.5} {y + 2} {z + i // 8 + 0.5} {{{NO_SPEED},Tags:[e]}}" for i in range(40)])
            broken += sum(pos[1] == y for pos in step_game(a, 9))
            run_command(a, "kill @e[type=!player]")
            step_game(a, 21)
        assert least <= broken <= most, (kind, broken)
