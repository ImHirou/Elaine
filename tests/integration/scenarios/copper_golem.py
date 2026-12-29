# SPDX-License-Identifier: GPL-3.0-or-later
# The copper golem (server/mobs/mob_copper_golem.cpp): what it carries from chest to chest, how it goes green and stands still at
# last, what a hand and a bolt do to it, its flower.

GOLEM_AT, IDLE, GETS, GETS_NOTHING, DROPS, DROPS_NOTHING = mc.COPPER_GOLEM_DATA["kCopperGolemState"], 0, 1, 2, 3, 4   # CopperGolemState
READY = "Brain:{memories:{}}"           # of a brain that is read of a tag: it does not wait for its first three seconds or so
ANTENNA = 7                             # EquipmentSlot.SADDLE


def _golem_state(e) -> int:
    return e.data.get(GOLEM_AT, (0, IDLE))[1]


def _green(e) -> int:
    return e.data.get(mc.COPPER_GOLEM_DATA["kWeatherState"], (0, 0))[1]


def _in_chest(a: Client, pos: tuple) -> dict:
    """{slot: (item, count)} of a container, as an operator is told it."""
    got = run_command(a, f"data get block {pos[0]} {pos[1]} {pos[2]} Items")["said"]
    if got[0].get("translate") != "commands.data.block.query":
        return {}
    one = lambda what, text: re.search(what, text).group(1)
    return {int(one(r"Slot: (\d+)b", t)): (one(r'id: "minecraft:(\w+)"', t), int(one(r"count: (\d+)", t)))
            for t in re.findall(r"\{[^{}]*\}", shown(got[0]["with"][-1]))}


def _in_hand(a: Client) -> str | None:
    """What the golem tagged g holds, as an operator is told it; None: nothing."""
    said = run_command(a, "data get entity @e[tag=g,limit=1] equipment.mainhand")["said"][0]
    return shown(said["with"][-1]) if said.get("translate") == "commands.data.entity.query" else None


def _lids(a: Client, pos: tuple, mark: int = 0) -> list:
    """How many had the chest open, each time it said so - which is in the tick behind the one it is opened in: block events go out
    before the entities have their turn."""
    return [e[2] for e in a.block_events[mark:] if e[0] == pos and e[1] == 1]


def _golem_heard(a: Client, name: str) -> int:
    return sum(s[0] == mc.SOUND[name] for s in a.sounds)


@test()
def test_copper_golem_carries(srv: Server):
    """It goes to the copper chest about it, has its lid up for three seconds, and leaves with sixteen of the first stack there is
    (TransportItemsBetweenContainers: pickupItemFromContainer), heard after half a second; and puts them where some of it is
    already, onto what there is and into the first slot that is empty (addItemsToContainer)."""
    a = brain_start(srv)
    copper, chest = (14, -60, 8), (14, -60, 13)
    setblock(a, copper, 'copper_chest[facing=west]{Items:[{Slot:3b,id:"minecraft:stone",count:20},{Slot:9b,id:"minecraft:dirt",count:2}]}')
    setblock(a, chest, 'chest[facing=west]{Items:[{Slot:0b,id:"minecraft:stone",count:60},{Slot:1b,id:"minecraft:dirt",count:1}]}')
    del a.block_events[:], a.sounds[:]
    golem = _mob(a, "kCopperGolem", f'summon copper_golem 10.5 -60 10.5 {{{READY},Tags:["g"]}}')
    assert _in_hand(a) is None

    assert _until(a, lambda: _golem_state(golem) == GETS, 150) is not None, (golem.pos, _brain(a, golem))
    assert _flat_distance(golem, 14.5, 8.5) < 1.8 and _golem_heard(a, "kBlockCopperChestOpen") == 1, (golem.pos, a.sounds)
    stood = golem.pos
    step_game(a, 7)
    assert _golem_heard(a, "kEntityCopperGolemNoItemGet") == 0, a.sounds       # (what COPPER_GOLEM_ITEM_GET is called)
    step_game(a, 1)
    assert _golem_heard(a, "kEntityCopperGolemNoItemGet") == 1, a.sounds
    step_game(a, 50)
    assert _golem_state(golem) == GETS and _in_chest(a, copper)[3] == ("stone", 20) and set(_lids(a, copper)) == {1}, a.block_events
    step_game(a, 1)
    assert _golem_state(golem) == IDLE and _in_chest(a, copper) == {3: ("stone", 4), 9: ("dirt", 2)}, _in_chest(a, copper)
    assert _golem_heard(a, "kBlockCopperChestClose") == 1, a.sounds
    assert '"minecraft:stone"' in _in_hand(a) and "count: 16" in _in_hand(a), _in_hand(a)
    assert math.dist(golem.pos, stood) < 0.2, (golem.pos, stood)
    step_game(a, 1)
    assert _lids(a, copper)[-1] == 0, a.block_events

    assert _until(a, lambda: _golem_state(golem) == DROPS, 150) is not None, (golem.pos, _brain(a, golem))
    assert golem.equipment[0] == plain("kStone", 16), golem.equipment
    step_game(a, 8)
    assert _golem_heard(a, "kEntityCopperGolemItemDrop") == 1 and set(_lids(a, chest)) == {1}, (a.sounds, a.block_events)
    step_game(a, 51)
    assert _in_chest(a, chest) == {0: ("stone", 64), 1: ("dirt", 1), 2: ("stone", 12)}, _in_chest(a, chest)
    assert _in_hand(a) is None and _golem_state(golem) == IDLE, _in_hand(a)


@test()
def test_copper_golem_looks_for_the_same(srv: Server):
    """With something in its hand it goes to chests, and to no copper one, the nearest first; where there is something else in one
    and none of that, it shakes its head and remembers that it was there; an empty one will do. With an empty hand and nothing in
    the copper chest it does so too - and as that was the last there is, it forgets where it was, and looks again in seven seconds."""
    a = brain_start(srv)
    copper, other, empty = (11, -60, 11), (13, -60, 8), (13, -60, 13)
    setblock(a, copper, "copper_chest")
    setblock(a, other, 'trapped_chest{Items:[{Slot:0b,id:"minecraft:stone",count:1}]}')
    setblock(a, empty, "chest")
    del a.block_events[:], a.sounds[:]
    golem = _mob(a, "kCopperGolem", f'summon copper_golem 10.5 -60 9.5 {{{READY},equipment:{{mainhand:{{id:"minecraft:dirt",count:5}}}},Tags:["g"]}}')
    visited = lambda: re.findall(r"\[I; (-?\d+), (-?\d+), (-?\d+)\]", _entity_tag(a, "@e[tag=g,limit=1]", "Brain.memories"))
    assert _until(a, lambda: _golem_state(golem) != IDLE, 150) is not None, (golem.pos, _brain(a, golem))
    assert _golem_state(golem) == DROPS_NOTHING, (golem.pos, golem.data)
    assert visited() == [tuple(map(str, other))], visited()
    step_game(a, 8)
    assert _golem_heard(a, "kEntityCopperGolemItemNoDrop") == 1 and set(_lids(a, other)) == {1} and _lids(a, copper) == [], (a.sounds, a.block_events)
    step_game(a, 51)
    assert _golem_state(golem) == IDLE and _in_chest(a, other) == {0: ("stone", 1)}
    assert _until(a, lambda: _golem_state(golem) != IDLE, 150) is not None, (golem.pos, _brain(a, golem))
    assert _golem_state(golem) == DROPS and sorted(visited()) == sorted(tuple(map(str, p)) for p in (other, empty)), visited()
    step_game(a, 59)
    assert _in_chest(a, empty) == {0: ("dirt", 5)} and visited() == [], (_in_chest(a, empty), visited())
    # Nothing in its hand: the copper chest, which has nothing either.
    assert _until(a, lambda: _golem_state(golem) != IDLE, 150) is not None, (golem.pos, _brain(a, golem))
    assert _golem_state(golem) == GETS_NOTHING, golem.data
    step_game(a, 8)
    assert _golem_heard(a, "kEntityCopperGolemNoItemNoGet") == 1 and set(_lids(a, copper)) == {1}, (a.sounds, a.block_events)
    step_game(a, 53)        # (sixty, and then the look that finds no other)
    assert 130 <= int(_memories(a, golem)["transport_items_cooldown_ticks"]) <= 140 and visited() == [], _brain(a, golem)
    mark = len(a.block_events)
    step_game(a, 120)
    assert _lids(a, copper, mark) in ([], [0]), a.block_events[mark:]
    assert _until(a, lambda: _golem_state(golem) == GETS_NOTHING, 200) is not None, (golem.pos, _brain(a, golem))


@test()
def test_copper_golem_leaves_chests_alone(srv: Server):
    """No chest for it: one that is locked, one with a block on its lid, one that is nine blocks over it, one that is walled in - which
    it remembers as one it cannot get to, as long as it has another to go to. On a lead it wants none, nor in the seconds it is new."""
    a = brain_start(srv)
    full = 'Items:[{Slot:0b,id:"minecraft:stone",count:9}]'
    locked, covered, walled, high = (12, -60, 6), (12, -60, 8), (12, -60, 11), (9, -51, 12)
    setblock(a, locked, f'copper_chest{{{full},lock:{{items:"minecraft:stick"}}}}')
    setblock(a, covered, f"copper_chest{{{full}}}")
    setblock(a, (covered[0], -59, covered[2]), "stone")
    run_command(a, f"fill {walled[0] - 1} -60 {walled[2] - 1} {walled[0] + 1} -58 {walled[2] + 1} glass")
    setblock(a, walled, f"copper_chest{{{full}}}")
    setblock(a, high, f"copper_chest{{{full}}}")
    del a.block_events[:]
    golem = _mob(a, "kCopperGolem", f'summon copper_golem 9.5 -60 9.5 {{{READY},Tags:["g"]}}')
    rested = set()
    for _ in range(300):
        step_game(a, 1)
        rested.add(_memories(a, golem)["transport_items_cooldown_ticks"])
        assert _golem_state(golem) == IDLE
    # (It wanted the one it cannot get to, found no other, and rests from that: seven seconds each time.)
    assert any(ticks != "-" and int(ticks) > 130 for ticks in rested) and not a.block_events, (rested, a.block_events)
    # One more, farther off: it goes there, and remembers of the other that there is no way to it.
    run_command(a, "kill @e[type=copper_golem]")
    step_game(a, 22)
    far = (9, -60, 17)
    setblock(a, far, f"copper_chest{{{full}}}")
    golem = _mob(a, "kCopperGolem", f'summon copper_golem 9.5 -60 9.5 {{{READY},Tags:["g"]}}')
    assert _until(a, lambda: _golem_state(golem) == GETS, 300) is not None and _flat_distance(golem, far[0] + 0.5, far[2] + 0.5) < 1.8, (golem.pos, _brain(a, golem))
    memories = _entity_tag(a, "@e[tag=g,limit=1]", "Brain.memories")
    assert "unreachable_transport_block_positions" in memories and "[I; %d, %d, %d]" % walled in memories, memories
    setblock(a, far, "air")
    # ---- on a lead, beside one that is as it should be
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    fence, good = (9, -60, 9), (11, -60, 9)
    setblock(a, fence, "oak_fence")
    setblock(a, good, f"copper_chest{{{full}}}")
    del a.block_events[:]
    led = _mob(a, "kCopperGolem", f'summon copper_golem 9.5 -60 10.8 {{{READY},leash:[I;9,-60,9],Tags:["g"]}}')
    step_game(a, 200)
    assert _golem_state(led) == IDLE and not a.block_events, (led.pos, a.block_events)
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    # ---- one that is new: sixty to a hundred ticks (CopperGolem's constructor)
    new = _mob(a, "kCopperGolem", "summon copper_golem 9.5 -60 10.8")
    step_game(a, 1)
    waits = int(_memories(a, new)["transport_items_cooldown_ticks"])
    assert 58 <= waits <= 99, waits
    step_game(a, 55)
    assert not a.block_events, a.block_events
    assert _until(a, lambda: _golem_state(new) == GETS, 250) is not None, (new.pos, _brain(a, new))


@test()
def test_copper_golem_waits_its_turn(srv: Server):
    """Within three blocks of a chest that somebody has open it stands and waits (startQueuing) till that one is through: a player,
    or another golem. Two golems at a copper chest never have it open together, and each has its share."""
    a = brain_start(srv)
    copper = (12, -60, 8)
    setblock(a, copper, 'copper_chest{Items:[{Slot:0b,id:"minecraft:stone",count:20}]}')
    click(a, copper, 1, 1)
    collect(a)
    assert a.window is not None, "the chest is open"
    del a.block_events[:]
    golem = _mob(a, "kCopperGolem", f'summon copper_golem 12.5 -60 15.5 {{{READY},Tags:["g"]}}')
    assert _until(a, lambda: _flat_distance(golem, 12.5, 8.5) < 4.2, 100) is not None, (golem.pos, _brain(a, golem))
    step_game(a, 20)
    stood = golem.pos
    step_game(a, 80)
    assert _golem_state(golem) == IDLE and math.dist(golem.pos, stood) < 0.05 and _flat_distance(golem, 12.5, 8.5) > 2.0, (golem.pos, stood)
    assert set(_lids(a, copper)) <= {1}, a.block_events
    close_window(a)
    collect(a)
    assert _until(a, lambda: _golem_state(golem) == GETS, 60) is not None, (golem.pos, _brain(a, golem))
    # ---- another comes while it stands there
    second = _mob(a, "kCopperGolem", f'summon copper_golem 15.5 -60 8.5 {{{READY},Tags:["h"]}}')
    mark = len(a.block_events)
    assert _until(a, lambda: _golem_state(second) != IDLE, 200) is not None, (second.pos, _brain(a, second))
    assert _golem_state(golem) == IDLE and max(_lids(a, copper, mark)) == 1, a.block_events[mark:]
    step_game(a, 60)
    assert golem.equipment[0] == plain("kStone", 16) and second.equipment[0] == plain("kStone", 4), (golem.equipment, second.equipment)
    assert _in_chest(a, copper) == {}, _in_chest(a, copper)


@test()
def test_copper_golem_and_a_double_chest(srv: Server):
    """At a pair of chests it has both lids up, and puts what it holds into the right half, which has the first of the slots. They
    come down with the next count each of them makes (a double chest never says who has it open), within five ticks. A golem that is
    driven off lets go of a chest in the same way."""
    a = brain_start(srv)
    left, right = (13, -60, 11), (14, -60, 11)
    setblock(a, left, "chest[facing=north]")
    setblock(a, right, "chest[facing=north,type=right]")
    del a.block_events[:]
    golem = _mob(a, "kCopperGolem", f'summon copper_golem 11.5 -60 8.5 {{{READY},equipment:{{mainhand:{{id:"minecraft:stone",count:3}}}},Tags:["g"]}}')
    assert _until(a, lambda: _golem_state(golem) == DROPS, 150) is not None, (golem.pos, _brain(a, golem))
    step_game(a, 1)
    assert (_lids(a, left), _lids(a, right)) == ([1], [1]), a.block_events
    step_game(a, 58)
    assert _golem_state(golem) == IDLE and _in_chest(a, right) == {0: ("stone", 3)} and _in_chest(a, left) == {}, (_in_chest(a, left), _in_chest(a, right))
    step_game(a, 6)
    assert _lids(a, left)[-1] == 0 and _lids(a, right)[-1] == 0, a.block_events
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    # ---- it asks no more of the two than it has to (CompoundContainer): what it holds is in the right half, and the left one's loot
    # stays a table
    for at in (left, right):
        setblock(a, at, "air")
    left, right = (13, -60, 14), (14, -60, 14)
    setblock(a, left, 'chest[facing=north]{LootTable:"minecraft:chests/igloo_chest"}')
    setblock(a, right, 'chest[facing=north,type=right]{Items:[{Slot:0b,id:"minecraft:stone",count:1}]}')
    golem = _mob(a, "kCopperGolem", f'summon copper_golem 12.5 -60 11.5 {{{READY},equipment:{{mainhand:{{id:"minecraft:stone",count:3}}}},Tags:["g"]}}')
    assert _until(a, lambda: _golem_state(golem) == DROPS, 150) is not None, (golem.pos, _brain(a, golem))
    step_game(a, 59)
    assert _in_chest(a, right) == {0: ("stone", 4)}, _in_chest(a, right)
    table = run_command(a, "data get block %d %d %d LootTable" % left)["said"][0]
    assert table["translate"] == "commands.data.block.query" and "igloo_chest" in shown(table["with"][-1]), table
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    # ---- half of the pair goes while it stands there: it asks for the chest anew as it acts (getBlockEntityContainer), and puts what it
    # holds into what is left of it
    setblock(a, left, "air")
    setblock(a, right, "air")
    left, right = (13, -60, 5), (14, -60, 5)
    setblock(a, left, "chest[facing=north]")
    setblock(a, right, "chest[facing=north,type=right]")
    golem = _mob(a, "kCopperGolem", f'summon copper_golem 12.5 -60 2.5 {{{READY},equipment:{{mainhand:{{id:"minecraft:stone",count:3}}}},Tags:["g"]}}')
    assert _until(a, lambda: _golem_state(golem) == DROPS, 150) is not None, (golem.pos, _brain(a, golem))
    step_game(a, 20)
    setblock(a, right, "air")
    step_game(a, 39)
    assert _golem_state(golem) == IDLE and _in_chest(a, left) == {0: ("stone", 3)}, (_golem_state(golem), _in_chest(a, left))
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    # ---- hurt at its work: it runs (AnimalPanic), and shows that it is at nothing (CopperGolem.actuallyHurt)
    copper = (13, -60, 8)
    setblock(a, copper, 'copper_chest{Items:[{Slot:0b,id:"minecraft:stone",count:3}]}')
    golem = _mob(a, "kCopperGolem", f'summon copper_golem 10.5 -60 8.5 {{{READY},Tags:["g"]}}')
    assert _until(a, lambda: _golem_state(golem) == GETS, 150) is not None, (golem.pos, _brain(a, golem))
    run_command(a, "damage @e[tag=g,limit=1] 1 minecraft:cactus")
    assert _golem_state(golem) == IDLE, golem.data
    assert _until(a, lambda: _lids(a, copper)[-1] == 0, 30) is not None, a.block_events
    assert _in_chest(a, copper) == {0: ("stone", 3)}, _in_chest(a, copper)


@test()
def test_copper_golem_and_who_else_has_it_open(srv: Server):
    """A chest that is open counts every five ticks who has it so (ContainerOpenersCounter.recheckOpeners) - a trapped one too: a
    golem that is driven off it takes its signal along. Who watches is not counted, whatever they were as they opened it, and
    not counted down as they close it (ChestBlockEntity.stopOpen): the lid stays up for who has it open."""
    a = brain_start(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    collect(a), collect(b)
    trapped, lamp, dark = (13, -60, 8), (14, -60, 8), mc.BLOCK["kRedstoneLamp"]
    setblock(a, trapped, 'trapped_chest{Items:[{Slot:0b,id:"minecraft:stone",count:1}]}')
    setblock(a, lamp, "redstone_lamp")
    golem = _mob(a, "kCopperGolem", f'summon copper_golem 10.5 -60 10.5 {{{READY},equipment:{{mainhand:{{id:"minecraft:dirt",count:5}}}},Tags:["g"]}}')
    assert _until(a, lambda: _golem_state(golem) == DROPS_NOTHING, 150) is not None, (golem.pos, _brain(a, golem))
    assert a.block_at(lamp) == dark - 1, a.block_at(lamp)
    step_game(a, 12)
    assert a.block_at(lamp) == dark - 1 and _lids(a, trapped)[-1] == 1, a.block_events
    run_command(a, "damage @e[tag=g,limit=1] 1 minecraft:cactus")
    # (Its sensor finds that it was hurt within twenty ticks, the chest that it is gone within five, and the lamp goes out in four.)
    assert _until(a, lambda: a.block_at(lamp) == dark, 45) is not None and _lids(a, trapped)[-1] == 0, a.block_events
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    # ---- a player who opened one, and watches since
    chest = (10, -60, 11)
    setblock(a, chest, "chest")
    change_mode(a, "gamemode survival")
    click(a, chest, 1, 1)
    collect(a), collect(b)
    step_game(a, 1)         # (block events are a game tick's)
    assert a.window is not None and _lids(a, chest) == [1], a.block_events
    change_mode(a, "gamemode spectator")
    step_game(a, 7)
    assert _lids(a, chest)[-1] == 0, a.block_events
    click(b, chest, 1, 1)
    collect(b), collect(a)
    step_game(a, 1)
    assert b.window is not None and _lids(a, chest)[-1] == 1, a.block_events
    mark = len(a.block_events)
    close_window(a)
    collect(a), collect(b)
    step_game(a, 7)
    assert set(_lids(a, chest, mark)) == {1}, a.block_events[mark:]


@test()
def test_copper_golem_is_heard_to_empty_its_hand(srv: Server):
    """What it puts onto a stack that is there is taken out of the stack in its hand, and nobody hears it; what goes into a slot of
    its own is a stack that its hand has no more: UNEQUIP (addItemsToContainer, LivingEntity.onEquipItem)."""
    a = brain_start(srv)
    told = events_told(a)
    chest = (13, -60, 8)
    setblock(a, (13, -60, 11), "sculk_sensor")
    for count, heard, left in ((60, 0, {0: ("stone", 64)}), (62, 1, {0: ("stone", 64), 1: ("stone", 2)})):
        setblock(a, chest, f'chest{{Items:[{{Slot:0b,id:"minecraft:stone",count:{count}}}]}}')
        golem = _mob(a, "kCopperGolem", f'summon copper_golem 11.5 -60 6.5 {{{READY},equipment:{{mainhand:{{id:"minecraft:stone",count:4}}}},Tags:["g"]}}')
        assert _until(a, lambda: _golem_state(golem) == DROPS, 150) is not None, golem.pos
        step_game(a, 58)
        told()
        step_game(a, 1)
        assert _in_chest(a, chest) == left and len(told("Unequip")) == heard, (_in_chest(a, chest), heard)
        step_game(a, 1)
        assert not golem.equipment.get(0), golem.equipment
        run_command(a, "kill @e[type=copper_golem]")
        setblock(a, chest, "air")
        step_game(a, 22)


@test()
def test_copper_golem_opens_a_door(srv: Server):
    """The chest is in a room with a door of wood: it opens it, goes in, and shuts it behind it (InteractWithDoor)."""
    a = brain_start(srv)
    run_command(a, "fill 11 -60 7 16 -58 12 stone_bricks")
    run_command(a, "fill 12 -60 8 15 -58 11 air")
    door, copper = (11, -60, 9), (15, -60, 9)
    setblock(a, door, "oak_door[facing=east,half=lower]")
    setblock(a, (11, -59, 9), "oak_door[facing=east,half=upper]")
    setblock(a, copper, 'copper_chest{Items:[{Slot:0b,id:"minecraft:stone",count:3}]}')
    shut = a.block_at(door)
    golem = _mob(a, "kCopperGolem", f'summon copper_golem 9.5 -60 11.5 {{{READY},Tags:["g"]}}')
    was = [shut]
    for _ in range(250):
        now = step_game(a, 1).get(door, was[-1])
        if now != was[-1]:
            was.append(now)
        if _golem_state(golem) == GETS:
            break
    assert _golem_state(golem) == GETS and golem.pos[0] > 12, (golem.pos, _brain(a, golem))
    assert len(was) == 3 and was[0] == was[2] == shut, was


@test()
def test_copper_golem_and_whose_door_it_is(srv: Server):
    """Which doors a mob shuts (InteractWithDoor): one that stands open is none of its own as it comes to it, and is one as it goes
    through - it is shut behind it. While another golem is on its way through it stays open, and that one shuts it. And of one that
    is more than three blocks off it knows nothing any more."""
    a = brain_start(srv)
    run_command(a, "fill 11 -60 7 21 -58 12 stone_bricks")
    run_command(a, "fill 12 -60 8 20 -58 11 air")
    door, copper = (11, -60, 9), (20, -60, 9)
    setblock(a, copper, 'copper_chest{Items:[{Slot:0b,id:"minecraft:stone",count:40}]}')
    now = [0]

    def hang(is_open: bool) -> int:
        """The door, as it is told of it: its state."""
        for half, y in (("lower", -60), ("upper", -59)):
            setblock(a, (11, y, 9), f"oak_door[facing=east,half={half},open={str(is_open).lower()}]")
        now[0] = a.block_at(door)
        return now[0]

    def step() -> int:
        now[0] = step_game(a, 1).get(door, now[0])
        return now[0]
    knows = lambda e: _memories(a, e)["doors_to_close"] not in ("-", "[]")      # (a set that is emptied is there still)
    shut, stands_open = hang(False), hang(True)
    # (InteractWithDoor looks at the node it goes to every tick till that is another, and then not for twenty: at 0.086 blocks a tick
    # that is every other node, counted from the one behind that it starts in - so it matters where each of these starts.)
    # ---- it finds it open. It looks as it goes to 10, and again as it goes from the door, 11, to 12.
    golem = _mob(a, "kCopperGolem", f'summon copper_golem 9.5 -60 9.5 {{{READY}}}')
    first = None
    for _ in range(120):
        state = step()
        if first is None and knows(golem):
            first = golem.pos[0]
        if state == shut:
            break
    assert first is not None and first > 10.9, (first, "it is told apart as it steps into the doorway, not before")
    assert now[0] == shut and golem.pos[0] > 11.9 and not knows(golem), (golem.pos, _brain(a, golem))
    # ---- two of them, one behind the other: it is not shut in the face of the second, who is in the doorway as the first looks back
    run_command(a, "kill @e[type=copper_golem]")
    step_game(a, 22)
    hang(False)
    ahead = _mob(a, "kCopperGolem", f'summon copper_golem 9.5 -60 9.5 {{{READY}}}')
    behind = _mob(a, "kCopperGolem", f'summon copper_golem 7.1 -60 9.5 {{{READY}}}')
    assert any(step() == stands_open for _ in range(60)), (ahead.pos, _brain(a, ahead))
    assert any(step() == shut for _ in range(120)), (ahead.pos, behind.pos, _brain(a, ahead), _brain(a, behind))
    assert ahead.pos[0] > 11.9 and behind.pos[0] > 11.9, (ahead.pos, behind.pos)
    # ---- it has opened one, and is somewhere else
    run_command(a, "kill @e[type=copper_golem]")
    step_game(a, 22)
    hang(False)
    golem = _mob(a, "kCopperGolem", f'summon copper_golem 8.5 -60 9.5 {{{READY},Tags:["g"]}}')
    assert any(step() == stands_open for _ in range(60)) and knows(golem), (golem.pos, _brain(a, golem))
    run_command(a, "tp @e[tag=g] 8.5 -60 15.5")
    assert _until(a, lambda: not knows(golem), 40) is not None, _brain(a, golem)       # (its way is another, and its next look is due)
    assert a.block_at(door) == stands_open and golem.pos[2] > 12, golem.pos


@test()
def test_copper_golem_was_there_once(srv: Server):
    """The places its brain keeps are a set (MemoryModuleType.VISITED_BLOCK_POSITIONS: "xmap(Sets::newHashSet, ...)"): one that a tag
    lists eleven times is one, and it is not at the end of its search for it."""
    a = brain_start(srv)
    place = '{dimension:"minecraft:overworld",pos:[I;1,2,3]}'
    _mob(a, "kCopperGolem", 'summon copper_golem 10.5 -60 10.5 {NoAI:1b,Tags:["g"],Brain:{memories:{"minecraft:visited_block_positions":{ttl:5000L,value:['
                            + ",".join([place] * 11) + "]}}}}")
    kept = _entity_tag(a, "@e[tag=g,limit=1]", "Brain.memories")
    assert kept.count("[I; 1, 2, 3]") == 1, kept


@test()
def test_copper_golem_goes_green(srv: Server):
    """It is a stage greener every seven hours or so, by the world's clock (updateWeathering) - whether it thinks or not -, and
    sounds like what it is; one that is waxed is not. The last stage has no time to come."""
    a = brain_start(srv)
    now = _game_time(a)
    golems = {tag: _mob(a, "kCopperGolem", f'summon copper_golem {9.5 + i * 1.5} -60 5.5 {{NoAI:1b,{more}Tags:["{tag}"]}}')
              for i, (tag, more) in enumerate((("soon", f"next_weather_age:{now + 3}L,"), ("new", ""),
                                               ("waxed", "next_weather_age:-2L,"),
                                               ("last", f'next_weather_age:1L,weather_state:"weathered",')))}
    when = lambda tag: int(_entity_tag(a, f"@e[tag={tag},limit=1]", "next_weather_age").rstrip("L"))
    state = lambda tag: _entity_tag(a, f"@e[tag={tag},limit=1]", "weather_state").strip('"')
    assert when("new") == -1 and [_green(golems[t]) for t in ("soon", "new", "waxed", "last")] == [0, 0, 0, 2]
    step_game(a, 1)
    assert now + 504000 <= when("new") <= now + 1 + 552000, when("new")
    assert (when("last"), state("last"), _green(golems["last"])) == (0, "oxidized", 3)
    step_game(a, 1)
    assert (when("soon"), state("soon")) == (now + 3, "unaffected")
    step_game(a, 1)
    assert now + 3 + 504000 <= when("soon") <= now + 3 + 552000 and (state("soon"), _green(golems["soon"])) == ("exposed", 1), when("soon")
    assert (when("waxed"), state("waxed")) == (-2, "unaffected")
    # (getLongOr of a fraction: DoubleTag.longValue is the floor of it - and that is waxed.)
    _mob(a, "kCopperGolem", 'summon copper_golem 9.5 -60 8.5 {NoAI:1b,next_weather_age:-1.5d,Tags:["half"]}')
    assert when("half") == -2, when("half")
    # What it sounds like, by its age.
    for age, hurt, dies in (("exposed", "kEntityCopperGolemHurt", "kEntityCopperGolemDeath"),
                            ("weathered", "kEntityCopperGolemWeatheredHurt", "kEntityCopperGolemWeatheredDeath"),
                            ("oxidized", "kEntityCopperGolemOxidizedHurt", "kEntityCopperGolemOxidizedDeath")):
        _mob(a, "kCopperGolem", f'summon copper_golem 9.5 -60 11.5 {{NoAI:1b,next_weather_age:-2L,weather_state:"{age}",Tags:["one"]}}')
        step_game(a, 1)
        del a.sounds[:]
        run_command(a, "damage @e[tag=one,limit=1] 1 minecraft:cactus")
        assert _golem_heard(a, hurt) == 1, (age, a.sounds)
        step_game(a, 22)        # (who has just been hurt dies unheard)
        run_command(a, "kill @e[tag=one]")
        assert _golem_heard(a, dies) == 1, (age, a.sounds)
        step_game(a, 22)


@test()
def test_copper_golem_becomes_a_statue(srv: Server):
    """An oxidized golem stands still at last (turnToStatue: by a draw a tick): an oxidized statue in one of four poses, turned as
    it was, with its name; its flower lies there, and its lead - while the game rule has it so. One whose feet are in a block does
    not."""
    a = brain_start(srv)
    S, first = mc.SOUND, mc.BLOCK["kOxidizedCopperGolemStatue"]         # standing, north, dry
    places = [(5 + i, -60, z) for z in (12, 14) for i in range(6)]
    setblock(a, (4, -60, 13), "oak_fence")
    setblock(a, (8, -60, 5), "white_carpet")
    stays = _mob(a, "kCopperGolem", 'summon copper_golem 8.5 -59.9375 5.5 {NoAI:1b,weather_state:"oxidized",next_weather_age:0L}')
    for i, (x, y, z) in enumerate(places):
        _mob(a, "kCopperGolem", f'summon copper_golem {x + 0.5} {y} {z + 0.5} {{NoAI:1b,Silent:0b,weather_state:"oxidized",next_weather_age:0L,'
                                f'Rotation:[90f,0f],CustomName:"Bob",equipment:{{saddle:{{id:"minecraft:poppy"}}}},drop_chances:{{saddle:2f}}'
                                + (",leash:[I;4,-60,13]" if i == 0 else "") + "}")
    del a.sounds[:]
    stand = {}
    for _ in range(60):         # (one in 172 a tick: that one of twelve is left after six thousand has odds of one in 10^14)
        stand.update({p: s for p, s in step_game(a, 100).items() if s != AIR})
        if len(stand) == len(places):
            break
    assert set(stand) == set(places), stand
    assert all((s - first) % 8 == 2 * 2 and 0 <= (s - first) // 8 < 4 for s in stand.values()), stand      # (west: the third of `facing`)
    assert list(of_type(a, "kCopperGolem")) == [stays.id], of_type(a, "kCopperGolem")
    assert _golem_heard(a, "kEntityCopperGolemBecomeStatue") == len(places), len(a.sounds)
    assert all("Bob" in tag_of(a, p, "components") for p in places)
    assert sum(e.data[D_ITEM][1][1] for e in items_of(a, "kPoppy")) == len(places), of_type(a, "kItem")
    leads = lambda: sum(e.data[D_ITEM][1][1] for e in items_of(a, "kLead"))
    assert leads() == 1, of_type(a, "kItem")
    # ---- and without the rule entity_drops the lead is gone with it (turnToStatue: removeLeash)
    run_command(a, "gamerule entity_drops false")
    last = (3, -60, 13)
    _mob(a, "kCopperGolem", 'summon copper_golem 3.5 -60 13.5 {NoAI:1b,weather_state:"oxidized",next_weather_age:0L,leash:[I;4,-60,13]}')
    assert _until_by(a, lambda: 0 <= a.block_at(last) - first < 32, 6000, 100), a.block_at(last)
    assert leads() <= 1, of_type(a, "kItem")


@test()
def test_copper_golem_in_a_hand(srv: Server):
    """An empty hand is given what it holds, thrown over (mobInteract: BehaviorUtils.throwItem); honeycomb waxes it, once; an axe
    takes the wax off, and then the green, a stage a click; and on one that is as new it does nothing."""
    a = brain_start(srv)
    change_mode(a, "gamemode survival")
    x, y, z = SPAWN[0] + 2, SPAWN[1], SPAWN[2]
    golem = _mob(a, "kCopperGolem", f'summon copper_golem {x} {y} {z} {{NoAI:1b,weather_state:"exposed",equipment:{{mainhand:{{id:"minecraft:dirt",count:5}}}},'
                                    'Tags:["g"]}')
    when = lambda: int(_entity_tag(a, "@e[tag=g,limit=1]", "next_weather_age").rstrip("L"))
    step_game(a, 1)

    def use(item: str | None, count: int = 1) -> tuple:
        """A click with that in the hand: (level events, sounds that go with the golem, what is left in the hand)."""
        run_command(a, "clear @s")
        if item:
            run_command(a, f"give @s minecraft:{item} {count}")
        hold(a, 0)
        events, heard = len(a.level_events), len(a.entity_sounds)
        _use_on(a, golem, None)
        step_game(a, 1)
        return [e[0] for e in a.level_events[events:]], [s[0] for s in a.entity_sounds[heard:]], server_menu(a)[36]

    assert use(None) == ([], [], None)
    (thrown,) = items_of(a, "kDirt")
    assert thrown.data[D_ITEM][1][1] == 5 and thrown.spawned[0][:3:2] == (x, z) and thrown.spawned[1][0] < -0.2, thrown.spawned
    assert _in_hand(a) is None
    run_command(a, "kill @e[type=item]")
    assert when() > 504000
    del a.sounds[:]
    assert use("honeycomb", 3) == ([3003], [], plain("kHoneycomb", 2)) and when() == -2 and _golem_heard(a, "kItemHoneycombWaxOn") == 1, a.sounds
    assert use("honeycomb", 3) == ([], [], plain("kHoneycomb", 3)) and when() == -2
    SCRAPE = mc.SOUND["kItemAxeScrape"]
    events, heard, axe = use("iron_axe")
    assert (events, heard, axe[2].get("kDamage"), _green(golem)) == ([3004], [SCRAPE], 1, 1) and when() > 504000, (events, heard, axe)
    events, heard, axe = use("iron_axe")
    assert (events, heard, axe[2].get("kDamage"), _green(golem)) == ([3005], [SCRAPE], 1, 0), (events, heard, axe)
    assert use("iron_axe") == ([], [], plain("kIronAxe")) and _green(golem) == 0


@test()
def test_copper_golem_struck_by_lightning(srv: Server):
    """A bolt takes a stage of the green off, one a bolt however often it hits, and off the last there is none to take. To one that is
    waxed it does nothing (CopperGolem.thunderHit: "&& !isWaxed()")."""
    a, bolt = lightning_start(srv)
    x, y, z = SPAWN[0] + 4, SPAWN[1], SPAWN[2]
    golem = _mob(a, "kCopperGolem", f'summon copper_golem {x} {y} {z} {{NoAI:1b,Invulnerable:1b,weather_state:"weathered",next_weather_age:-2L,Tags:["g"]}}')
    bolt_ends(a, bolt(x, y, z))
    assert _green(golem) == 2 and _entity_tag(a, "@e[tag=g,limit=1]", "next_weather_age") == "-2L", golem.data
    run_command(a, "data merge entity @e[tag=g,limit=1] {next_weather_age:-1L}")
    for left in (1, 0, 0):
        bolt_ends(a, bolt(x, y, z))
        assert _green(golem) == left, golem.data
        assert int(_entity_tag(a, "@e[tag=g,limit=1]", "next_weather_age").rstrip("L")) > 504000, "(its time is drawn anew)"


@test(heavy=True)
def test_copper_golem_is_given_a_poppy(srv: Server):
    """An iron golem that has held its poppy out to a copper golem for twenty seconds puts it on its antenna (OfferFlowerGoal.stop),
    once; and it lies there when the golem dies."""
    a = brain_start(srv)
    run_command(a, "time set 0")
    # (Each on a block of its own in the air. A stroll goes before an offer and ends it, and begins eleven times as often: up here
    # there is next to nowhere to go, and the way there is over as it begins - on the ground one without speed strolls for good.)
    x, y, z = SPAWN[0], -40, SPAWN[2] + 6
    golem = _mob(a, "kCopperGolem", f'summon copper_golem {x} {y} {z} {{NoAI:1b,Tags:["g"]}}')
    # (It is one draw in eight thousand every other tick: twenty-four of them begin within 670 ticks as the mean is.)
    for dx in (-4.5, -3, -1.5, 1.5, 3, 4.5):
        for dz in (-3, -1.5, 1.5, 3):
            setblock(a, (math.floor(x + dx), y - 1, math.floor(z + dz)), "stone")
            run_command(a, f"summon iron_golem {x + dx} {y} {z + dz} {{{NO_SPEED}}}")
    assert _until_by(a, lambda: (golem.equipment.get(ANTENNA) or (0,))[0] == I["kPoppy"], 12000, 100), (golem.equipment, len(of_type(a, "kIronGolem")))
    assert any(name == "entity_event" and what == 34 for name, _, what in a.entity_log), "one took its hand back"
    run_command(a, "kill @e[tag=g]")
    settle(a)
    assert [e.data[D_ITEM][1][1] for e in items_of(a, "kPoppy")] == [1], of_type(a, "kItem")


@test()
def test_copper_golem_is_kept_across_a_restart():
    """How green it is and when it is greener, what it holds, where it has been: and it is off again as soon as it is there."""
    world = tempfile.mkdtemp(prefix="world-copper-golem-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a = wet_start(srv)
        run_command(a, 'summon copper_golem 10.5 -60 10.5 {NoAI:1b,weather_state:"weathered",next_weather_age:900000L,equipment:{mainhand:{id:"minecraft:dirt",'
                       'count:5}},Brain:{memories:{"minecraft:visited_block_positions":{ttl:5000L,value:[{dimension:"minecraft:overworld",pos:[I;1,2,3]}]}}}}')
        run_command(a, "summon copper_golem 12.5 -60 10.5 {NoAI:1b,Tags:[\"plain\"]}")
        step_game(a, 1)

        def told() -> list:
            return [_entity_tag(a, "@e[type=copper_golem,tag=!plain,limit=1]", key) for key in
                    ("weather_state", "next_weather_age", "equipment.mainhand", "Brain.memories", "PersistenceRequired")] + \
                   [_entity_tag(a, "@e[tag=plain,limit=1]", key) for key in ("weather_state", "next_weather_age", "Brain")]
        before = told()
        assert before[:2] == ['"weathered"', "900000L"] and "[I; 1, 2, 3]" in before[3] and before[5] == '"unaffected"', before
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = Server(EXE, world=world)
        a = brain_start(srv)
        assert told() == before, told()
        (plain_one,) = [e for e in of_type(a, "kCopperGolem").values() if _green(e) == 0]
        assert _memories(a, plain_one)["transport_items_cooldown_ticks"] == "-", _brain(a, plain_one)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv is not None:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)
