# SPDX-License-Identifier: GPL-3.0-or-later
# The dolphin (server/mobs/mob_dolphin.cpp).

DOLPHIN_LOOKS_FOR_TREASURE = 38     # EntityEvent.DOLPHIN_LOOKING_FOR_TREASURE: its client has it sparkle


def _dolphin_tank(a: Client, x: int, z: int, wide: int = 11, deep: int = 6, y: int = -60) -> None:
    """A tank of glass full of water, open above: its water from (x, y + 1, z) on, `wide` by `wide` and `deep`."""
    run_command(a, f"fill {x - 1} {y} {z - 1} {x + wide} {y + deep} {z + wide} glass")
    run_command(a, f"fill {x} {y + 1} {z} {x + wide - 1} {y + deep} {z + wide - 1} water")


def _dolphin_goals(a: Client) -> None:
    """What mobs want is told to Alice from here on (_running)."""
    a.send("debug_subscription_request", mc.debug_subscription_request("kGoalSelectors"))
    settle(a)


@test()
def test_dolphin_dries_out_of_water(srv: Server):
    """Dolphin.tick: out of the water and of the rain it dries by one with every tick, and from nought on it is hurt by a point - every
    tenth tick, for what hurts as much again within ten does not -; on the ground it flops: up at half a block a tick, and turned
    somewhere else. Back in the water, which it is heard to go into, it is as moist as ever. One with NoAI does not dry, and has all its air at once."""
    a = wet_start(srv)
    _dolphin_tank(a, 12, 2)
    x, y, z = 4.5, -60, 4.5
    dolphin = _mob(a, "kDolphin", f"summon dolphin {x} {y} {z} {{{NO_SPEED},Moistness:3,Health:10f}}")
    asked = lambda path: _entity_tag(a, _by_uuid(dolphin), path)       # noqa: E731
    step_game(a, 2)
    assert (asked("Moistness"), asked("Health")) == ("1", "10.0f")
    highest, turned = y, set()
    for _ in range(6):
        step_game(a, 1)
        highest = max(highest, float(asked("Pos[1]").rstrip("d")))
        turned.add(asked("Rotation[0]"))
    assert (asked("Moistness"), asked("Health")) == ("-5", "9.0f")
    assert highest > y + 0.4 and len(turned) > 1, (highest, turned)
    step_game(a, 7)
    assert (asked("Moistness"), asked("Health")) == ("-12", "8.0f")
    assert dolphin.data[mc.DOLPHIN_DATA["kMoistnessLevel"]][1] < 0
    mark = len(a.sounds)
    run_command(a, f"tp {_by_uuid(dolphin)} 17.5 -57 7.5")
    step_game(a, 2)
    settle(a)
    # (Entity.doWaterSplashEffect: its class's sound, as it was slow - Dolphin.getSwimSplashSound.)
    splashes = {mc.SOUND[name] for name in ("kEntityDolphinSplash", "kEntityGenericSplash")} & {s[0] for s in a.sounds[mark:]}
    assert splashes == {mc.SOUND["kEntityDolphinSplash"]}, a.sounds[mark:]
    assert asked("Moistness") == "2400" and dolphin.data[mc.DOLPHIN_DATA["kMoistnessLevel"]][1] == 2400
    # One less than the least int there is is the largest: as moist as can be.
    run_command(a, "kill " + _by_uuid(dolphin))
    dolphin = _mob(a, "kDolphin", f"summon dolphin {x} {y} {z} {{{NO_SPEED},Moistness:-2147483648,Health:10f}}")
    step_game(a, 1)
    assert (asked("Moistness"), asked("Health")) == ("2147483647", "10.0f")
    run_command(a, "kill " + _by_uuid(dolphin))
    dolphin = _mob(a, "kDolphin", f"summon dolphin {x} {y} {z} {{NoAI:1b,Moistness:3,Air:5s}}")
    step_game(a, 5)
    assert (asked("Moistness"), asked("Air")) == ("3", "4800s")


@test()
def test_dolphin_is_fed_fish(srv: Server):
    """Dolphin.mobInteract: a fish is eaten - heard, one less in the hand of who is not creative. A young one is a tenth nearer to grown for
    it, for good; a grown one is one that was given a fish, and is after treasure with its next look - which this world has none of:
    it is stuck, and the fish forgotten (DolphinSwimToTreasureGoal). What is no fish it does not take."""
    a = wet_start(srv)
    _dolphin_tank(a, 10, 4, wide=9, deep=2)
    change_mode(a, "gamemode survival")
    run_command(a, "give @s cod 5")
    run_command(a, "give @s cooked_salmon 5")
    run_command(a, "give @s apple 5")
    BOOL, got_fish, eats = mc.SERIALIZER["kBoolean"], mc.DOLPHIN_DATA["kGotFish"], mc.SOUND["kEntityDolphinEat"]
    left = lambda: [stack[1] if stack else 0 for stack in server_menu(a)[36:39]]        # noqa: E731
    assert left() == [5, 5, 5]

    def fed(e, slot: int) -> bool:
        """Whether it was heard to eat what is in that place of the hotbar."""
        mark = len(a.sounds)
        hold(a, slot)
        _use_on(a, e, None)
        settle(a)
        return eats in [s[0] for s in a.sounds[mark:]]

    young = _mob(a, "kDolphin", f"summon dolphin 10.8 -59 6.5 {{{NO_SPEED},Age:-24000}}")
    asked = lambda e, path: _entity_tag(a, _by_uuid(e), path)       # noqa: E731
    assert not fed(young, 2) and left() == [5, 5, 5]
    # "(int) ((float) (24000 / 20) * 0.1f)" seconds
    assert fed(young, 0) and left() == [4, 5, 5]
    assert (asked(young, "Age"), asked(young, "ForcedAge"), asked(young, "GotFish")) == ("-21600", "2400", "0b")
    grown = _mob(a, "kDolphin", f"summon dolphin 10.8 -59 9.5 {{{NO_SPEED}}}")
    assert not fed(grown, 2) and asked(grown, "GotFish") == "0b"
    assert fed(grown, 1) and left() == [4, 4, 5]
    assert asked(grown, "GotFish") == "1b" and grown.data[got_fish] == (BOOL, True), grown.data
    step_game(a, 6)
    settle(a)
    assert asked(grown, "GotFish") == "0b" and grown.data[got_fish] == (BOOL, False), grown.data


@test(heavy=True, level_type="minecraft:normal", level_seed=20261123)
def test_dolphin_finds_treasure(srv: Server):
    """DolphinSwimToTreasureGoal.start where there is something to find: the nearest shipwreck or ocean ruin (#dolphin_located) is
    looked for by a worker, and when it is back the dolphin sparkles (entity event 38), and is after it - with its fish still. Two
    that ask at once are told one after the other; what is found for one that is gone meanwhile nobody is told."""
    srv.console("tick freeze")
    srv.wait_log("The game is frozen")
    a = srv.client()
    j = join(a, "Alice")
    a.send("player_loaded")
    collect(a, ticks=4)
    make_op(srv, a, "Alice")
    x, _, z = (math.floor(v) for v in j["teleport"]["pos"])
    _dolphin_tank(a, x - 4, z - 4, wide=9, deep=6, y=200)
    looks, waits, gone = (_mob(a, "kDolphin", f"summon dolphin {x + 0.5} 203 {z + dz} {{GotFish:1b}}") for dz in (-2.5, 0.5, 3.5))
    mark = len(a.entity_log)
    step_game(a, 4)
    run_command(a, "kill " + _by_uuid(gone))
    step_game(a, 21)
    sparkles = lambda e: ("entity_event", DOLPHIN_LOOKS_FOR_TREASURE) in log_of(a, e.id, mark)      # noqa: E731
    for _ in range(4000):
        collect(a, ticks=1)
        if sparkles(looks) and sparkles(waits):
            break
    assert sparkles(looks) and sparkles(waits), "nothing was found"
    assert _entity_tag(a, _by_uuid(looks), "GotFish") == "1b"
    # The last of them is over when another is answered.
    mark_said = len(a.chat)
    a.send("chat_command", mc.mc_str("locate structure #minecraft:dolphin_located"))
    for _ in range(4000):
        collect(a, ticks=1)
        if len(a.chat) > mark_said:
            break
    (said,) = a.said(mark_said)
    a.mark_chat_read()
    assert said["translate"] == "commands.locate.structure.success" and gone.id not in a.entities, said


@test()
def test_dolphin_gives_grace_to_who_swims(srv: Server):
    """DolphinSwimWithPlayerGoal: whoever swims - sprints with their eyes under water - within ten blocks of a dolphin has it swim
    along, and its grace for five seconds, again and again (one tick in six); who only stands in the water has nothing of it, and the
    goal ends with their swimming."""
    a, b = srv.client(), srv.client()
    join(a, "Alice")
    jb = join(b, "Bob")
    a.expect("player_info_update")
    for c in (a, b):
        c.send("player_loaded")
        c.ignore = c.ignore | {"block_update", "section_blocks_update", "light_update"}
    settle(a, b)
    make_op(srv, a, "Alice")
    run_command(a, "tick freeze")
    settle(b)
    idb = jb["login"]["entity_id"]
    _dolphin_goals(a)
    run_command(a, "tp @s 0.5 -60 0.5")     # (she is nearer to nobody than Bob)
    x, y, z = (math.floor(v) for v in SPAWN)
    run_command(a, f"fill {x - 4} {y - 1} {z - 4} {x + 6} {y + 5} {z + 6} glass")
    run_command(a, f"fill {x - 3} {y} {z - 3} {x + 5} {y + 5} {z + 5} water")
    dolphin = _mob(a, "kDolphin", f"summon dolphin {x + 4.5} {y + 1} {z + 4.5}")
    grace, along = mc.EFFECT["kDolphinsGrace"], "DolphinSwimWithPlayerGoal"
    step_game(a, 20)
    settle(b)
    assert grace not in b.effects.get(idb, {}) and along not in _running(a, dolphin), (b.effects, _running(a, dolphin))
    b.send("player_command", varint(idb) + varint(1) + varint(0))       # START_SPRINTING
    settle(b, a)
    step_game(a, 4)
    settle(b)
    assert b.effects[idb][grace][:2] == (0, 100), b.effects
    assert along in _running(a, dolphin), _running(a, dolphin)
    given = sum(1 for what in b.effect_log if what[:3] == ("update", idb, grace))
    step_game(a, 60)
    settle(b)
    # (Thirty looks, one in six - none of them: 0.004.)
    assert sum(1 for what in b.effect_log if what[:3] == ("update", idb, grace)) > given
    b.send("player_command", varint(idb) + varint(2) + varint(0))
    settle(b, a)
    step_game(a, 4)
    assert along not in _running(a, dolphin), _running(a, dolphin)


@test()
def test_dolphin_plays_with_what_floats(srv: Server):
    """pickUpItem, PlayWithItemsGoal and MoveToItemGoal: a dolphin that may pick things up takes all of what floats by into its
    mouth, and throws it out again with its next look, ahead of it, where nobody may take it for two seconds; then it is after
    it, and heard to play. One that may not - a tag that says nothing of it - takes nothing."""
    a = wet_start(srv)
    _dolphin_goals(a)
    _dolphin_tank(a, 12, 4, wide=9, deep=4)
    stick = '{Item:{id:"minecraft:stick",count:3},PickupDelay:0s}'
    shy = _mob(a, "kDolphin", f"summon dolphin 16.5 -58 8.5 {{{NO_SPEED}}}")
    run_command(a, "summon item 16.5 -58 8.5 " + stick)
    step_game(a, 10)
    assert shy.equipment == {} and len(items_of(a, "kStick")) == 1, shy.equipment
    assert _entity_tag(a, _by_uuid(shy), "CanPickUpLoot") == "0b"
    run_command(a, "kill @e[type=item]")
    run_command(a, f"tp {_by_uuid(shy)} 0.5 -60 0.5")
    step_game(a, 2)
    bold = _mob(a, "kDolphin", f"summon dolphin 16.5 -58 8.5 {{CanPickUpLoot:1b,{NO_SPEED}}}")
    run_command(a, "summon item 16.5 -58 8.5 " + stick)
    mark = len(a.entity_log)
    step_game(a, 5)
    settle(a)
    told = [what for name, what in log_of(a, bold.id, mark) if name == "set_equipment"]
    assert told == [{MAINHAND: plain("kStick", 3)}, {MAINHAND: None}], told
    (thrown,) = items_of(a, "kStick")
    assert thrown.data[D_ITEM][1] == plain("kStick", 3), thrown.data
    assert 35 <= int(_entity_tag(a, "@e[type=item,limit=1]", "PickupDelay").rstrip("s")) <= 40
    # (Not while it is on its way elsewhere, a goal that goes before this one: with no speed it gives that up after a while.)
    mark = len(a.sounds)
    for _ in range(100):
        step_game(a, 10)
        if mc.SOUND["kEntityDolphinPlay"] in [s[0] for s in a.sounds[mark:]]:
            break
    else:
        raise AssertionError((_running(a, bold), a.sounds[mark:]))


@test()
def test_dolphin_wears_no_helmet(srv: Server):
    """Dolphin.canDispenserEquipIntoSlot: "slot == EquipmentSlot.MAINHAND && canPickUpLoot()". A helmet that a dispenser would put on
    any other mob that picks things up is thrown out before it - and is in its mouth in the same tick."""
    a = wet_start(srv)
    dolphin = _mob(a, "kDolphin", "summon dolphin 13.5 -60 12.5 {NoAI:1b,CanPickUpLoot:1b}")
    setblock(a, (12, -60, 12), 'dispenser[facing=east]{Items:[{Slot:0b,id:"minecraft:iron_helmet",count:1}]}')
    setblock(a, (12, -60, 13), "redstone_block")
    step_game(a, 6)
    settle(a)
    assert dolphin.equipment == {MAINHAND: plain("kIronHelmet")}, dolphin.equipment


@test()
def test_dolphin_leaps(srv: Server):
    """DolphinJumpGoal: where the way ahead of it is open water with two blocks of air over it, it leaps now and then - out of the
    water, a block and more over it - and is heard to, the first time."""
    a = wet_start(srv)
    _dolphin_goals(a)
    # One block deep: wherever it is there, there is air over it. (Beside Alice, who stands on the grass.)
    run_command(a, "fill 0 -61 10 31 -61 31 water")
    dolphin = _mob(a, "kDolphin", "summon dolphin 16.5 -61 20.5")
    leaps, highest = False, -61.0
    for _ in range(600):
        step_game(a, 2)
        leaps = leaps or "DolphinJumpGoal" in _running(a, dolphin)
        if leaps:
            highest = max(highest, dolphin.pos[1])
        if highest > -59.4:
            break
    assert leaps and highest > -59.4, (leaps, highest)
    assert [s[0] for s in a.sounds].count(mc.SOUND["kEntityDolphinJump"]) == 1


@test()
def test_dolphin_is_after_who_hurt_it(srv: Server):
    """HurtByTargetGoal(this, Guardian.class) and MeleeAttackGoal: a dolphin goes for who hurts it - three points, and it is heard - but
    lets a guardian's hit be; and a young one goes for nobody (canAttack)."""
    a = wet_start(srv)
    BREATHES = 'active_effects:[{id:"minecraft:water_breathing",duration:-1}]'
    for by, more, bites in (("guardian", "", False), ("cow", "Age:-24000,", False), ("cow", "", True)):
        _dolphin_tank(a, 12, 2, wide=5, deep=4)
        dolphin = _mob(a, "kDolphin", f"summon dolphin 14.5 -58 4.5 {{{more}Health:10f}}")
        other = _mob(a, "k" + by.capitalize(), f"summon {by} 14.5 -58 6 {{NoAI:1b,{BREATHES}}}")
        health = float(_entity_tag(a, _by_uuid(other), "Health").rstrip("f"))
        step_game(a, 24)
        mark = len(a.sounds)
        run_command(a, f"damage {_by_uuid(dolphin)} 1 minecraft:mob_attack by {_by_uuid(other)}")
        step_game(a, 4)
        # (It bites once it has been where it was on its way to: one look in twenty ticks.)
        for _ in range(160 if bites else 20):
            step_game(a, 5)
            now = float(_entity_tag(a, _by_uuid(other), "Health").rstrip("f"))
            if now != health:
                break
        # (NoAI keeps a cow from no hurt: what it takes is a dolphin's attack_damage.)
        assert now == (health - 3 if bites else health), (by, more, now, health)
        assert (mc.SOUND["kEntityDolphinAttack"] in [s[0] for s in a.sounds[mark:]]) == bites
        run_command(a, "kill @e[type=!player]")
        step_game(a, 24)


@test()
def test_dolphin_follows_who_rows(srv: Server):
    """FollowPlayerRiddenEntityGoal(this, AbstractBoat.class): a boat within five blocks that a player rows has a dolphin follow, for as
    long as it gets on; one that lies still, with the player in it, does not."""
    (a,) = boat_pond(srv)
    _dolphin_goals(a)
    run_command(a, "fill 10 -62 2 31 -61 14 water")
    boat = _mob(a, "kOakBoat", f"summon oak_boat 12.5 {AFLOAT} 8.5 {{Rotation:[-90f,0f]}}")
    dolphin = _mob(a, "kDolphin", f"summon dolphin 12.5 -62 5.5 {{{NO_SPEED}}}")
    assert len(_board(a, boat.id)) == 1
    follows = "FollowPlayerRiddenEntityGoal"
    step_game(a, 20)
    assert follows not in _running(a, dolphin), _running(a, dolphin)
    # She rows while the game goes on: a twentieth of a block a tick.
    x, y, z = boat.pos
    a.send("chat_command", mc.mc_str("tick step 60"))
    followed = False
    for i in range(1, 81):
        a.send("move_vehicle", mc.move_vehicle(x + 0.05 * i, y, z, -90.0, 0.0, False))
        collect(a, ticks=1)
        followed = followed or follows in _running(a, dolphin)
    a.mark_chat_read()
    assert followed, _running(a, dolphin)
    step_game(a, 6)
    assert follows not in _running(a, dolphin), _running(a, dolphin)
