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
