# SPDX-License-Identifier: GPL-3.0-or-later
# What an animal that is somebody's does for it, whichever it is (docs/conventions/taming.md; src/server/mobs/tame.cpp,
# goals_tame.cpp). Shown by wolves, whose own scenarios are wolf.py's - with the helpers of that file.


@test()
def tame_animals_come_to_their_owner(srv: Server):
    """One whose owner is twelve blocks off is there at once, beside them (TamableAnimal.shouldTryTeleportToOwner: 144.0 is far,
    and less is not) - where it finds ground to stand on that is no leaves; not while it is led, sits in a boat, or its owner is a
    spectator (unableToMoveToOwner). One whose owner has left sits down though nobody told it, and gets up when they are back."""
    a, b = _wolf_start(srv)
    x, y, z = (math.floor(v) for v in SPAWN)
    HERS = f"{WOLF_HERS},Health:40f"

    def fresh() -> None:
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        run_command(a, "kill @e[type=!player]")
        step_game(a, 2)

    def off(e) -> float:
        """How far it is from her, along the one axis or the other."""
        return max(abs(e.pos[0] - SPAWN[0]), abs(e.pos[2] - SPAWN[2]))

    def comes(e, ticks: int = 40) -> bool:
        return _until(a, lambda: off(e) < 4.0, ticks) is not None

    near = _wolf(a, 11.9, 0, HERS)
    assert not comes(near, 60) and off(near) > 11.8, near.pos
    fresh()
    far = _wolf(a, 12, 0, HERS)
    assert comes(far) and off(far) >= 2.0, far.pos       # (none of the three by three about her)
    fresh()

    # Leaves under every place there is; and stone.
    run_command(a, f"fill {x - 4} {y - 1} {z - 4} {x + 4} {y - 1} {z + 4} oak_leaves[persistent=true]")
    far = _wolf(a, 14, 0, HERS)
    assert not comes(far, 60), far.pos
    run_command(a, f"fill {x - 4} {y - 1} {z - 4} {x + 4} {y - 1} {z + 4} stone")
    assert comes(far), far.pos
    fresh()

    # One that is tied to a fence.
    setblock(a, (x + 14, y, z), "oak_fence")
    far = _wolf(a, 14, 2, f"{HERS},leash:[I;{x + 14},{y},{z}]")
    assert not comes(far, 60) and far.leash_holder, (far.pos, far.leash_holder)
    setblock(a, (x + 14, y, z), "air")
    run_command(a, "kill @e[type=leash_knot]")
    assert comes(far, 60) and not far.leash_holder, (far.pos, far.leash_holder)
    fresh()

    # One in a boat.
    boat = _mob(a, "kOakBoat", f'summon oak_boat {SPAWN[0] + 14} {y} {SPAWN[2]} {{Passengers:[{{id:"minecraft:wolf",{HERS}}}]}}')
    (rider,) = of_type(a, "kWolf")
    step_game(a, 60)
    assert boat.passengers == [rider], boat.passengers
    run_command(a, "kill @e[type=oak_boat]")
    assert comes(a.entities[rider], 60), a.entities[rider].pos
    fresh()

    # A spectator's.
    change_mode(a, "gamemode spectator")
    far = _wolf(a, 14, 0, HERS)
    assert not comes(far, 60), far.pos
    change_mode(a, "gamemode creative")
    assert comes(far), far.pos
    fresh()

    # Bob's, who leaves and comes back.
    wolf = _wolf(a, 5, 0, HERS.replace(_wolf_owner("Alice"), _wolf_owner("Bob")) + ',Tags:["b"]')
    step_game(a, 6)
    assert _wolf_shows(wolf, "kFlags", 0) == WOLF_TAME, wolf.data
    b.close()
    a.expect("player_info_remove")
    step_game(a, 6)
    assert _wolf_shows(wolf, "kFlags", 0) == WOLF_TAME | WOLF_SITS and _wolf_tag(a, "b", "Sitting") == "0b", wolf.data
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    step_game(a, 6)
    assert _wolf_shows(wolf, "kFlags", 0) == WOLF_TAME, wolf.data


@test()
def tame_animals_mind_who_hurt_their_owner_and_how(srv: Server):
    """What hurts its owner has the animal at whoever is behind it, but where it is of a kind no wolf minds (#no_wolf_retaliation: a
    hot sulfur cube) - and nobody at whoever is its owner's too."""
    a, b = _wolf_start(srv)
    for name in ("Alice", "Bob"):
        run_command(a, f"gamemode survival {name}")
    settle(a, b)
    wolf = _wolf(a, 2, 1.2, f"{WOLF_HERS},Health:40f")
    step_game(a, 3)
    fights = lambda: "MeleeAttackGoal" in _running(a, wolf)      # noqa: E731
    run_command(a, "damage Alice 1 minecraft:sulfur_cube_hot by Bob")
    assert _until(a, fights, 60) is None, _running(a, wolf)
    run_command(a, "damage Alice 1 minecraft:player_attack by Bob")
    assert _until(a, fights, 60) is not None, _running(a, wolf)


@test(gamemode="survival")
def tame_animals_are_spared_by_a_mace(srv: Server):
    """A mace that comes down throws whoever stands about its victim - but no animal of its holder's, and none of the victim's
    (MaceItem.knockbackPredicate)."""
    a, b, ida, idb, pig = fight_start(srv, "mace")
    of_pig = "Owner:[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(a.entities[pig].uuid))
    # (All that are somebody's sit: they take no side in it.)
    wolves = {}
    for name, more, dx, dz in (("his", f'{_wolf_owner("Bob")},Sitting:1b', 2.0, 0.0), ("the pig's", f"{of_pig},Sitting:1b", 0.0, 2.0),
                               ("nobody's", "", 1.6, 1.6)):
        had = set(of_type(a, "kWolf"))
        more = f"{more}," if more else ""
        srv.console(f"summon wolf {PIG_AT[0] + dx} {PIG_AT[1]} {PIG_AT[2] + dz} {{{more}{NO_SPEED},OnGround:1b}}")
        settle(a, b, ticks=4)
        (wolves[name],) = set(of_type(a, "kWolf")) - had
    hold(b, 0)
    settle(a, b, ticks=45)          # (a mace's arm rests for a second and two thirds)
    bx, by, bz = SPAWN[0] + 2, SPAWN[1], SPAWN[2]
    mark = len(a.entity_log)
    b.go(bx, by + 2.5, bz, ground=False)
    settle(a, b, ticks=2)
    b.send_together(("move_player_pos", struct.pack(">dddB", bx, by + 0.5, bz, 0)), ("attack", varint(pig)), ("punch",))
    settle(a, b, ticks=2)
    b.send("move_player_pos", struct.pack(">dddB", bx, by, bz, 1))
    settle(a, b, ticks=4)
    assert a.damage_events[-1][1] == mc.DAMAGE_TYPE["minecraft:mace_smash"], a.damage_events[-1]
    up = {name: max([e[2][1] for e in a.entity_log[mark:] if e[0] == "set_entity_motion" and e[1] == eid], default=0.0) for name, eid in wolves.items()}
    assert up["nobody's"] > 0.5 and up["his"] <= 0.0 and up["the pig's"] <= 0.0, up


@test()
def tame_nautiluses_may_be_saddled(srv: Server):
    """The saddle and the armor of a nautilus go onto one that is tame and grown, out of a hand and out of a dispenser
    (AbstractNautilus.canUseSlot, canDispenserEquipIntoSlot), and onto no other; the saddle is heard as a nautilus's, in water as
    one in water (getEquipSound)."""
    a = monster_start(srv)
    SADDLE, BODY = mc.EQUIPMENT_SLOT["kSaddle"], mc.EQUIPMENT_SLOT["kBody"]
    gun, trigger, front = (12, -60, 12), (12, -60, 13), (13.5, -60.0, 12.5)
    HERS = _wolf_owner("Alice")

    def nautilus(more: str, kind: str = "nautilus"):
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)
        run_command(a, "kill @e[type=!player]")
        step_game(a, 2)
        e = _mob(a, "kNautilus" if kind == "nautilus" else "kZombieNautilus", f"summon {kind} {front[0]} {front[1]} {front[2]} {{NoAI:1b,{more}}}")
        step_game(a, 2)
        del a.sounds[:]
        return e

    def fired(item: str) -> None:
        setblock(a, trigger, "air")
        setblock(a, gun, "air")
        setblock(a, gun, f'dispenser[facing=east]{{Items:[{{Slot:0b,id:"minecraft:{item}",count:1}}]}}')
        setblock(a, trigger, "redstone_block")
        step_game(a, 6)

    for more in ("OnGround:1b", f"{HERS},Age:-24000"):
        e = nautilus(more)
        _use_on(a, e, I["kSaddle"])
        assert not e.equipment, (more, e.equipment)
        fired("saddle")
        fired("iron_nautilus_armor")
        assert not e.equipment and len(of_type(a, "kItem")) == 2, (more, e.equipment)
    for kind in ("nautilus", "zombie_nautilus"):
        e = nautilus(HERS, kind)
        _use_on(a, e, I["kSaddle"])
        step_game(a, 1)
        assert set(e.equipment) == {SADDLE} and _hears_of(a, "kItemNautilusSaddleEquip") == [(1.0, 1.0)], (kind, e.equipment, a.sounds)
        fired("iron_nautilus_armor")
        assert set(e.equipment) == {SADDLE, BODY} and not of_type(a, "kItem"), (kind, e.equipment)
        e = nautilus(HERS, kind)
        fired("saddle")
        assert set(e.equipment) == {SADDLE}, (kind, e.equipment)
    # In water: two blocks of it, between glass.
    x, y, z = (math.floor(v) for v in front)
    e = nautilus(HERS)
    run_command(a, f"fill {x - 1} {y} {z - 1} {x + 1} {y + 1} {z + 1} glass")
    run_command(a, f"fill {x} {y} {z} {x} {y + 1} {z} water")
    step_game(a, 2)
    del a.sounds[:]
    _use_on(a, e, I["kSaddle"])
    step_game(a, 1)
    assert set(e.equipment) == {SADDLE} and _hears_of(a, "kItemNautilusSaddleUnderwaterEquip") == [(1.0, 1.0)], (e.equipment, a.sounds)
