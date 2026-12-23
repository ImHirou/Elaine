# SPDX-License-Identifier: GPL-3.0-or-later
# The dolphin (server/mobs/mob_dolphin.cpp).

DOLPHIN_LOOKS_FOR_TREASURE = 38     # EntityEvent.DOLPHIN_LOOKING_FOR_TREASURE: its client has it sparkle


def _dolphin_tank(a: Client, x: int, z: int, wide: int = 11, deep: int = 6, y: int = -60) -> None:
    """A tank of glass full of water: its water from (x, y + 1, z) on, `wide` by `wide` and `deep` - and four blocks of air over it
    under a lid, for a dolphin that goes up for a look goes over a wall that ends with the water."""
    run_command(a, f"fill {x - 1} {y} {z - 1} {x + wide} {y + deep + 5} {z + wide} glass")
    run_command(a, f"fill {x} {y + deep + 1} {z} {x + wide - 1} {y + deep + 4} {z + wide - 1} air")
    run_command(a, f"fill {x} {y + 1} {z} {x + wide - 1} {y + deep} {z + wide - 1} water")


def _dolphin_hole(a: Client, long: int = 3) -> None:
    """Water three wide and two deep, from (22, -59, 7) to (24, -58, 9) or further north, and stone about it for as far as a stroll
    may go: there is no other place to stroll to (WaterBoundPathNavigation.isStableDestination), and hardly a look finds one of
    these - so a dolphin in there is at what comes behind a stroll with it, a fight and what it plays with. Alice stands on top, and
    hears it."""
    run_command(a, "fill 11 -64 -10 35 -50 20 stone")
    run_command(a, f"fill 22 -59 {10 - long} 24 -58 9 water")
    run_command(a, "tp @s 23.5 -49 8.5")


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
    assert asked("Rotation[0]") == "0.0f"
    step_game(a, 2)
    assert (asked("Moistness"), asked("Health")) == ("1", "10.0f")
    # (It has flopped once by then, and does not again while it is looked at: turned from how it was made.)
    highest, turned = y, {"0.0f"}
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
    looked for by a worker, and when it is back the dolphin sparkles (entity event 38), and swims there - with its fish still. Two
    that ask at once are told one after the other; what is found for one that is gone meanwhile nobody is told."""
    srv.console("tick freeze")
    srv.wait_log("The game is frozen")
    a = srv.client()
    j = join(a, "Alice")
    a.send("player_loaded")
    collect(a, ticks=4)
    make_op(srv, a, "Alice")
    x, _, z = (math.floor(v) for v in j["teleport"]["pos"])

    def told() -> tuple:
        """Where the nearest of them is, as an operator is answered - behind every search that was asked for before."""
        mark = len(a.chat)
        a.send("chat_command", mc.mc_str("locate structure #minecraft:dolphin_located"))
        for _ in range(4000):
            collect(a, ticks=1)
            if len(a.chat) > mark:
                break
        (said,) = a.said(mark)
        a.mark_chat_read()
        assert said["translate"] == "commands.locate.structure.success", said
        place = said["with"][1]["with"][0]["with"]
        return place[0], place[2]

    # A pool up in the air, as wide as what she sees, with a lid on it.
    WIDE = 24
    for lo, hi, what in ((200, 206, "glass"), (201, 204, "water")):
        edge = WIDE if what == "glass" else WIDE - 1
        run_command(a, f"fill {x - edge} {lo} {z - edge} {x + edge} {hi} {z + edge} {what}")
    run_command(a, f"fill {x - WIDE + 1} 205 {z - WIDE + 1} {x + WIDE - 1} 205 {z + WIDE - 1} air")
    wreck = told()
    looks, waits, gone = (_mob(a, "kDolphin", f"summon dolphin {x + 0.5} 202 {z + dz} {{GotFish:1b}}") for dz in (-1.5, 0.5, 2.5))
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
    assert told() == wreck and gone.id not in a.entities
    for e in (looks, waits):
        assert _entity_tag(a, _by_uuid(e), "GotFish") == "1b"
    # And there they go, as far as the pool: where one is furthest along that way it is further along than aside.
    way = (wreck[0] - x, wreck[1] - z)
    far = math.hypot(*way)
    assert far > 2 * WIDE, (wreck, x, z)
    best = {looks.id: (0.0, 0.0), waits.id: (0.0, 0.0)}
    for _ in range(60):
        step_game(a, 5)
        for e in (looks, waits):
            dx, dz = e.pos[0] - x, e.pos[2] - z
            along, aside = (dx * way[0] + dz * way[1]) / far, abs(dx * way[1] - dz * way[0]) / far
            best[e.id] = max(best[e.id], (along, aside))
        if min(best.values())[0] > 15:
            break
    assert all(along > 15 and aside < along for along, aside in best.values()), (best, wreck, x, z)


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
    step_game(a, 120)
    settle(b)
    # (Sixty looks, one in six - none of them: 0.00002.)
    assert sum(1 for what in b.effect_log if what[:3] == ("update", idb, grace)) > given
    b.send("player_command", varint(idb) + varint(2) + varint(0))
    settle(b, a)
    step_game(a, 4)
    assert along not in _running(a, dolphin), _running(a, dolphin)


@test()
def test_dolphin_plays_with_what_floats(srv: Server):
    """MoveToItemGoal: a dolphin goes to what lies in the water within eight blocks, and is heard to play. One that may not pick things
    up - a tag that says nothing of it - takes nothing. One that may takes all of it into its mouth (pickUpItem), and throws it out
    again with its next look (PlayWithItemsGoal), ahead of it, where nobody may take it for two seconds."""
    a = wet_start(srv)
    _dolphin_hole(a, long=9)
    stick = '{Item:{id:"minecraft:stick",count:3},PickupDelay:0s}'
    shy = _mob(a, "kDolphin", "summon dolphin 23.5 -58.5 8.5")
    run_command(a, "summon item 23.5 -58.5 2.5 " + stick)
    assert _entity_tag(a, _by_uuid(shy), "CanPickUpLoot") == "0b"
    (lies,) = items_of(a, "kStick")
    nearest, plays = 6.0, False
    for _ in range(60):
        step_game(a, 5)
        nearest = min(nearest, _flat_distance(shy, lies.pos[0], lies.pos[2]))
        plays = mc.SOUND["kEntityDolphinPlay"] in [s[0] for s in a.sounds]
        if nearest < 1.5 and plays:     # (one that only strolls, which comes before play, may pass it by)
            break
    assert nearest < 1.5 and plays, (nearest, shy.pos, lies.pos, a.sounds)
    step_game(a, 10)
    assert shy.equipment == {} and items_of(a, "kStick") == [lies], shy.equipment
    run_command(a, "kill @e[type=item]")
    run_command(a, f"tp {_by_uuid(shy)} 0.5 -60 0.5")
    step_game(a, 2)
    bold = _mob(a, "kDolphin", "summon dolphin 23.5 -58.5 8.5 {CanPickUpLoot:1b}")
    run_command(a, "summon item 23.5 -58.5 8.5 " + stick)
    mark = len(a.entity_log)
    step_game(a, 5)
    settle(a)
    told = [what for name, what in log_of(a, bold.id, mark) if name == "set_equipment"]
    assert told == [{MAINHAND: plain("kStick", 3)}, {MAINHAND: None}], told
    (thrown,) = items_of(a, "kStick")
    assert thrown.data[D_ITEM][1] == plain("kStick", 3), thrown.data
    assert 35 <= int(_entity_tag(a, "@e[type=item,limit=1]", "PickupDelay").rstrip("s")) <= 40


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
    water, whose surface is at -60.1 - and is heard to, the first time."""
    a = wet_start(srv)
    # One block deep: wherever it is there, there is air over it. Alice is over the middle of it, and hears all of it.
    run_command(a, "fill 6 -61 10 26 -61 30 water")
    run_command(a, "tp @s 16.5 -57 20.5")
    dolphin = _mob(a, "kDolphin", "summon dolphin 16.5 -61 20.5")
    leaps = lambda: [s[0] for s in a.sounds].count(mc.SOUND["kEntityDolphinJump"])      # noqa: E731
    for _ in range(240):
        mark = len(a.entity_log)
        step_game(a, 10)
        if leaps():
            break
    assert leaps() == 1
    step_game(a, 16)
    highest = max(what[1][1] for name, what in log_of(a, dolphin.id, mark)
                  if name in ("move_entity_pos", "move_entity_pos_rot", "entity_position_sync"))
    assert highest > -59.7, highest


@test()
def test_dolphin_is_after_who_hurt_it(srv: Server):
    """HurtByTargetGoal(this, Guardian.class) and MeleeAttackGoal: a dolphin goes for who hurts it - three points, and it is heard - but
    lets a guardian's hit be; and a young one goes for nobody (canAttack)."""
    a = wet_start(srv)
    BREATHES = 'active_effects:[{id:"minecraft:water_breathing",duration:-1}]'
    # (Whoever is in there is within its reach. It looks whether it may bite once in twenty ticks.)
    _dolphin_hole(a)
    for by, more, bites in (("guardian", "", False), ("cow", "Age:-24000,", False), ("cow", "", True)):
        dolphin = _mob(a, "kDolphin", f"summon dolphin 23.5 -59 7.6 {{{more}Health:10f}}")
        other = _mob(a, "k" + by.capitalize(), f"summon {by} 23.5 -59 9 {{NoAI:1b,{BREATHES}}}")
        health = float(_entity_tag(a, _by_uuid(other), "Health").rstrip("f"))
        step_game(a, 24)
        mark = len(a.sounds)
        run_command(a, f"damage {_by_uuid(dolphin)} 1 minecraft:mob_attack by {_by_uuid(other)}")
        # (Of forty that bit the last did so in tick 55.)
        for ticks in [5] * 40 if bites else [150]:
            step_game(a, ticks)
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
