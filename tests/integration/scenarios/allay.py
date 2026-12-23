# SPDX-License-Identifier: GPL-3.0-or-later
# The allay (src/server/mobs/mob_allay.cpp): Allay, AllayAi, GoAndGiveItemsToTarget, StayCloseToTarget.

ALLAY_DATA = mc._constants("entities.hpp", "allay")
# One that goes nowhere, on the ground or off it - and does not fall: nothing pulls an allay down (travelFlying).
ALLAY_STILL = 'attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:flying_speed",base:0d}]'
ALLAY_NEUTRAL = 6       # SoundSource.NEUTRAL


def _allay_likes(name: str) -> str:
    """The entry of a Brain's memories that has it like the player of that name."""
    return '"minecraft:liked_player":{value:[I;%d,%d,%d,%d]}' % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name)))


def _allay_holds(item: str) -> str:
    return 'equipment:{mainhand:{id:"minecraft:%s",count:1}}' % item


def _allay_dances(e) -> bool:
    return e.data.get(ALLAY_DATA["kDancing"], (0, False))[1]


def _allay_can_duplicate(e) -> bool:
    return e.data.get(ALLAY_DATA["kCanDuplicate"], (0, True))[1]


def _allay_heard(c: Client, *names: str) -> list:
    """Of these sounds, those that were heard of a mob: (its name, whose, how loud, at which pitch)."""
    ids = {mc.SOUND_IDS[name]: name for name in names}
    return [(ids[s[0]], s[2], s[3], s[4]) for s in c.entity_sounds if s[0] in ids and s[1] == ALLAY_NEUTRAL]


def _allay_taken(c: Client, by: int, since: int = 0) -> int:
    """How many items this one was seen to take up."""
    return sum(what[1] for name, _, what in c.entity_log[since:] if name == "take_item_entity" and what[0] == by)


def _allay_lie(c: Client, item: str, but: set = frozenset()) -> list:
    """How many of an item lie about, a number for each entity - but for those of `but`."""
    return sorted(e.data[D_ITEM][1][1] for e in items_of(c, item) if e.id not in but)


def _allay_with_bob(srv: Server) -> tuple:
    a = brain_start(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    return a, b


@test()
def allay_takes_an_item_and_gives_it_back(srv: Server):
    """An item in the hand of a player is given to an allay whose hand is empty - one of it, for who is not creative -, which
    everybody else hears, and from then on it likes who gave it (Allay.mobInteract); a second one it does not take. An empty main
    hand - no other - takes it back: its arm swings, it likes nobody, and what it had found falls where it is. Whoever sees it is
    told of what it holds - if that is another item to it (equipmentHasChanged)."""
    a, b = _allay_with_bob(srv)
    x, y, z = SPAWN[0] + 2, SPAWN[1] + 1, SPAWN[2]
    GIVEN, TAKEN = "entity.allay.item_given", "entity.allay.item_taken"
    one = _mob(a, "kAllay", f'summon allay {x} {y} {z} {{{ALLAY_STILL},Tags:["one"]}}')
    seen = lambda: b.entities[one.id].equipment.get(0)
    step_game(a, 2)
    change_mode(a, "gamemode survival")
    b.expect("player_info_update")
    run_command(a, "give @s diamond 3")
    hold(a, 0)
    settle(a, b)
    assert _memories(a, one)["liked_player"] == "-" and one.pos == (x, y, z), (_memories(a, one), one.pos)

    # ---- given
    del a.entity_sounds[:], b.entity_sounds[:]
    for _ in range(2):      # (the second time nothing comes of it)
        _use_on(a, one, None)
        settle(a, b)
        assert server_menu(a)[36] == plain("kDiamond", 2), server_menu(a)[36]
    assert _allay_heard(b, GIVEN) == [(GIVEN, one.id, 2.0, 1.0)] and _allay_heard(a, GIVEN) == [], (a.entity_sounds, b.entity_sounds)
    step_game(a, 1)
    settle(a, b)
    assert seen() == plain("kDiamond") and _memories(a, one)["liked_player"] == "Alice", (seen(), _memories(a, one))
    assert _entity_tag(a, "@e[tag=one,limit=1]", "CanPickUpLoot") == "1b"

    # ---- taken back, by the main hand alone
    hold(a, 1)
    settle(a, b)
    _use_on(a, one, None, hand=1)
    settle(a, b)
    assert _allay_heard(b, TAKEN) == [] and server_menu(a)[36] == plain("kDiamond", 2)
    mark = len(b.entity_log)
    _use_on(a, one, None)
    settle(a, b)
    assert server_menu(a)[36] == plain("kDiamond", 3), server_menu(a)[36]
    assert _allay_heard(b, TAKEN) == [(TAKEN, one.id, 2.0, 1.0)] and _allay_heard(a, TAKEN) == [], (a.entity_sounds, b.entity_sounds)
    step_game(a, 1)
    settle(a, b)
    # (Alice's arm as well, behind it: "InteractionResult.SUCCESS".)
    assert [eid for name, eid, _ in b.entity_log[mark:] if name == "swing_animation"] == [one.id, a.entity_id], b.entity_log[mark:]
    assert seen() is None and _memories(a, one)["liked_player"] == "-", (seen(), _memories(a, one))
    assert not items_of(a, "kDiamond") and _entity_tag(a, "@e[tag=one,limit=1]", "CanPickUpLoot") == "0b"

    # ---- a diamond for a diamond, between two ticks: the one it has now has a name, and nobody is told of another
    hold(a, 0)
    settle(a, b)
    _use_on(a, one, None)
    step_game(a, 1)
    settle(a, b)
    assert seen() == plain("kDiamond"), b.entities[one.id].equipment
    run_command(a, "give @s diamond[custom_name='x']")
    mark = len(b.entity_log)
    for slot in (2, 1):         # (an empty hand, and the named one)
        hold(a, slot)
        settle(a, b)
        _use_on(a, one, None)
    step_game(a, 2)
    settle(a, b)
    assert "custom_name" in _entity_tag(a, "@e[tag=one,limit=1]", "equipment.mainhand.components"), "it has the other one"
    assert seen() == plain("kDiamond") and not [n for n in b.entity_log[mark:] if n[:2] == ("set_equipment", one.id)], b.entity_log[mark:]
    run_command(a, "kill @e[tag=one]")

    # ---- one that has found some: they fall, with no speed of their own, and it is said to have thrown them
    full = _mob(a, "kAllay", f'summon allay {x} {y} {z} {{{ALLAY_STILL},Tags:["full"],{_allay_holds("emerald")},'
                             f'Inventory:[{{id:"minecraft:emerald",count:5}}],Brain:{{memories:{{{_allay_likes("Carol")}}}}}}}')
    step_game(a, 1)         # (she is not here: it would throw them to who is)
    assert _brain(a, full)["inventory"] == "[5 minecraft:emerald]", _brain(a, full)
    hold(a, 2)              # (the emerald goes to the first slot that is free, as whatever is picked up does)
    _use_on(a, full, None)
    settle(a, b)
    (lies,) = items_of(a, "kEmerald")
    assert lies.data[D_ITEM][1] == plain("kEmerald", 5) and server_menu(a)[37] == plain("kEmerald"), (lies.data, server_menu(a))
    whose = _entity_tag(a, _dashed(full), "UUID")
    assert _entity_tag(a, _dashed(lies), "Thrower") == whose and _entity_tag(a, _dashed(lies), "Motion") == "[0.0d, 0.0d, 0.0d]"
    step_game(a, 1)
    assert _brain(a, full)["inventory"] == "" and _entity_tag(a, _dashed(full), "Inventory") == "[]"

    # ---- a dispenser puts nothing on it, whatever its tag says it may pick up (canDispenserEquipIntoSlot): the helmet flies out
    at = (math.floor(x) + 3, math.floor(SPAWN[1]), math.floor(z))
    bare = _mob(a, "kAllay", f'summon allay {at[0] + 0.5} {at[1] + 1} {at[2] + 0.5} {{{ALLAY_STILL},CanPickUpLoot:1b}}')
    setblock(a, at, 'dispenser[facing=up]{Items:[{Slot:0b,id:"minecraft:iron_helmet",count:1}]}')
    setblock(a, (at[0] + 1, at[1], at[2]), "redstone_block")
    step_game(a, 6)
    assert len(items_of(a, "kIronHelmet")) == 1 and not bare.equipment, (items_of(a, "kIronHelmet"), bare.equipment)


@test()
def allay_brings_what_is_like_what_it_holds(srv: Server):
    """An allay that holds a diamond goes to where others lie, whatever they are called (allayConsidersItemEqual), takes up all of
    them at once and nothing else, and brings them to who gave it the one it holds (GoAndGiveItemsToTarget): from less than three
    blocks off it throws them, one in every tick - and takes nothing up for three seconds. While mobs may do nothing to the world
    (the rule mob_griefing) it does not even look for them."""
    a = brain_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    run_command(a, f'summon item {x + 9} {y} {z + 2} {{Item:{{id:"minecraft:diamond",count:3,components:{{"minecraft:custom_name":"x"}}}}}}')
    run_command(a, f'summon item {x + 7} {y} {z + 2} {{Item:{{id:"minecraft:emerald",count:3}}}}')
    settle(a)
    one = _mob(a, "kAllay", f'summon allay {x + 5} {y + 1} {z} {{Tags:["one"],{_allay_holds("diamond")},'
                            f'Brain:{{memories:{{{_allay_likes("Alice")}}}}}}}')
    lay = {e.id for e in items_of(a, "kDiamond")}
    assert len(lay) == 1, lay
    run_command(a, "gamerule minecraft:mob_griefing false")
    wants = lambda: _memories(a, one)["nearest_visible_wanted_item"] != "-"
    assert _until(a, lambda: wants() or _allay_taken(a, one.id) > 0, 45) is None, (_brain(a, one), one.pos)
    run_command(a, "gamerule minecraft:mob_griefing true")
    # (NearestItemSensor looks once in twenty ticks, and there are some blocks to go: it keeps within sixteen of her. One that
    # hovers over them already takes them before it looks.)
    assert _until(a, lambda: wants() or _allay_taken(a, one.id) > 0, 21) is not None, _brain(a, one)
    assert _allay_taken(a, one.id) > 0 or _until(a, lambda: _allay_taken(a, one.id) > 0, 200) is not None, (one.pos, _brain(a, one))
    assert _allay_taken(a, one.id) == 3 and _allay_lie(a, "kDiamond") == [] and _allay_lie(a, "kEmerald") == [3]
    assert _brain(a, one)["inventory"] == "[3 minecraft:diamond]", _brain(a, one)
    # Back to her. (She may take them up as they fall: ten ticks after they were thrown, and no sooner.)
    assert _until(a, lambda: bool(_allay_lie(a, "kDiamond")), 300) is not None, (one.pos, _brain(a, one))
    assert _allay_lie(a, "kDiamond") == [1] and math.dist(one.pos, (x, y + 1.62, z)) < 4.0, (_allay_lie(a, "kDiamond"), one.pos)
    assert int(_memories(a, one)["item_pickup_cooldown_ticks"]) in (59, 60), _memories(a, one)
    assert _entity_tag(a, "@e[tag=one,limit=1]", "CanPickUpLoot") == "0b"
    step_game(a, 2)
    assert sum(_allay_lie(a, "kDiamond")) == 3 and _brain(a, one)["inventory"] == "", (_allay_lie(a, "kDiamond"), _brain(a, one))
    step_game(a, 30)
    assert _allay_taken(a, one.id) == 3 and _allay_lie(a, "kEmerald") == [3], "it takes nothing up so soon"


@test()
def allay_stays_near_whom_it_likes(srv: Server):
    """One that is sixteen blocks and more from who gave it what it holds goes to them (StayCloseToTarget), whatever else it was
    about - but not to one who only watches (AllayAi.getLikedPlayer), and one that likes nobody goes to nobody."""
    a = brain_start(srv)
    x, y, z = SPAWN
    likes = _mob(a, "kAllay", f'summon allay {x + 20} {y + 1} {z} {{{ALLAY_STILL},Tags:["likes"],Brain:{{memories:{{{_allay_likes("Alice")}}}}}}}')
    free = _mob(a, "kAllay", f'summon allay {x + 20} {y + 1} {z + 4} {{{ALLAY_STILL},Tags:["free"]}}')
    goes = lambda e: _memories(a, e)["walk_target"] == "Alice"
    assert _until(a, lambda: goes(likes), 5) is not None, _brain(a, likes)
    assert not goes(free) and _memories(a, likes)["look_target"] == "Alice", (_memories(a, free), _memories(a, likes))
    change_mode(a, "gamemode spectator")
    run_command(a, "kill @e[tag=likes]")
    watched = _mob(a, "kAllay", f'summon allay {x + 20} {y + 1} {z} {{{ALLAY_STILL},Tags:["w"],Brain:{{memories:{{{_allay_likes("Alice")}}}}}}}')
    assert _until(a, lambda: goes(watched) or goes(free), 40) is None, (_brain(a, watched), _brain(a, free))
    change_mode(a, "gamemode creative")
    assert _until(a, lambda: goes(watched), 5) is not None, _brain(a, watched)
    # With its speed it comes: to four blocks of her, and is not sent again while it is nearer than sixteen.
    for attribute in ("movement_speed", "flying_speed"):
        run_command(a, f"attribute @e[tag=w,limit=1] minecraft:{attribute} base set 0.1")
    assert _until(a, lambda: math.dist(watched.pos, (x, y, z)) < 6.0, 300) is not None, (watched.pos, _brain(a, watched))


@test()
def allay_dances_and_is_doubled(srv: Server):
    """A jukebox that plays has the allays about it dance - no further than ten blocks (Allay.JukeboxListener) - until it plays no
    more, or something hurts them. An amethyst shard to one that dances makes two of it: hearts, a chime that everybody else
    hears, and for five minutes neither is doubled again (duplicateAllay). To one that does not dance, or was doubled just now, it
    is an item like another."""
    a, put, hit, hold_ = block_start(srv)
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    box = (8, -60, 13)
    near = _mob(a, "kAllay", f'summon allay 8.5 -58.5 11 {{{ALLAY_STILL},Tags:["near"]}}')
    far = _mob(a, "kAllay", f'summon allay 8.5 -58.5 24.6 {{{ALLAY_STILL},Tags:["far"]}}')
    calm = _mob(a, "kAllay", f'summon allay 6 -58.5 8.5 {{{ALLAY_STILL},Tags:["calm"],DuplicationCooldown:3L}}')
    step_game(a, 1)
    assert _allay_can_duplicate(near) and not _allay_can_duplicate(calm)
    step_game(a, 2)
    assert _allay_can_duplicate(calm) and _entity_tag(a, "@e[tag=calm,limit=1]", "DuplicationCooldown") == "0L"

    # ---- a shard for one that does not dance is held, and nothing else
    CHIME = "block.amethyst_block.chime"
    _use_on(a, calm, I["kAmethystShard"])
    step_game(a, 1)
    assert calm.equipment.get(0) == plain("kAmethystShard") and len(of_type(a, "kAllay")) == 3, (calm.equipment, of_type(a, "kAllay"))

    # ---- a disc
    put(box, "jukebox")
    hold_(1, "kMusicDisc13", 1)
    settle(a)
    hit(box)
    assert _until(a, lambda: _allay_dances(near), 25) is not None, near.data        # (told of when it begins, and every twenty ticks)
    step_game(a, 25)
    assert _allay_dances(near) and not _allay_dances(far), (near.data, far.data)

    collect(b)      # (the jukebox, as Bob is shown it)

    # ---- doubled
    del a.entity_sounds[:], b.entity_sounds[:]
    mark = len(a.entity_log)
    _use_on(a, near, I["kAmethystShard"])
    settle(a, b)
    assert len(of_type(a, "kAllay")) == 4, of_type(a, "kAllay")
    (other,) = [e for e in of_type(a, "kAllay").values() if e.id not in (near.id, far.id, calm.id)]
    for attribute in ("movement_speed", "flying_speed"):        # (it is an allay like any other, and would go its ways)
        run_command(a, f"attribute {_dashed(other)} minecraft:{attribute} base set 0")
    assert other.pos == near.pos and _entity_tag(a, _dashed(other), "PersistenceRequired") == "1b", other.pos
    assert [_entity_tag(a, _dashed(e), "DuplicationCooldown") for e in (near, other)] == ["6000L", "6000L"]
    assert [eid for name, eid, what in a.entity_log[mark:] if name == "entity_event" and what == 18] == [near.id], a.entity_log[mark:]
    assert _allay_heard(b, CHIME) == [(CHIME, near.id, 2.0, 1.0)] and _allay_heard(a, CHIME) == [], (a.entity_sounds, b.entity_sounds)
    step_game(a, 5)
    assert not _allay_can_duplicate(near) and not _allay_can_duplicate(other)
    assert _entity_tag(a, _dashed(near), "DuplicationCooldown") == "5995L" and near.equipment.get(0) is None
    # Again, and too soon: it is given the shard.
    _use_on(a, near, I["kAmethystShard"])
    step_game(a, 1)
    assert len(of_type(a, "kAllay")) == 4 and near.equipment.get(0) == plain("kAmethystShard"), near.equipment

    # ---- a blow of Bob's: it panics as soon as its sensor has looked (one tick in twenty), and does not dance - for as long as it
    # does, a hundred ticks at the least, whatever plays
    assert _allay_dances(near) and _until(a, lambda: _allay_dances(other), 20) is not None
    strike(srv, a, b, near.id)
    assert _until(a, lambda: not _allay_dances(near), 22) is not None, near.data
    step_game(a, 41)
    assert not _allay_dances(near) and _allay_dances(other), (near.data, other.data)
    # ---- the disc out: the other one, which nobody hit, stops at once
    hold_(4)
    hit(box)
    step_game(a, 1)
    assert not _allay_dances(other), other.data
    # ---- in again, and the allay taken where it does not hear that any more: it looks once in a second whether it still does
    hold_(1)
    settle(a)
    hit(box)
    assert _until(a, lambda: _allay_dances(other), 25) is not None, other.data
    run_command(a, f"tp {_dashed(other)} 8.5 -58.5 26.5")
    assert _until(a, lambda: not _allay_dances(other), 20) is not None, other.data


@test()
def allay_brings_to_a_note_block_it_hears(srv: Server):
    """A note block that plays is heard by an allay within sixteen blocks, a tick a block (Allay.VibrationUser), and for thirty
    seconds that is where it brings what it finds, and no other is heard; when it is no note block any more it is forgotten, and
    who gave it what it holds is brought it again (AllayAi.getItemDepositPosition)."""
    a = brain_start(srv)
    x, y, z = SPAWN
    note, second = (math.floor(x) + 12, math.floor(y), math.floor(z) + 3), (math.floor(x) + 3, math.floor(y), math.floor(z) + 2)
    setblock(a, note, "note_block")
    setblock(a, second, "note_block")
    one = _mob(a, "kAllay", f'summon allay {x + 7} {y + 1} {z} {{{ALLAY_STILL},Tags:["one"],{_allay_holds("diamond")},'
                            f'Inventory:[{{id:"minecraft:diamond",count:4}}],Brain:{{memories:{{{_allay_likes("Alice")}}}}}}}')
    step_game(a, 2)
    assert _memories(a, one)["liked_noteblock"] == "-", _memories(a, one)
    # Played by hand, from beside it; the note is six blocks from its ears: chosen in the next tick, there six ticks later.
    a.vibrations.clear()
    run_command(a, f"tp @s {note[0] + 2.5} {y} {note[2] + 0.5} 90 40")
    give(a, 36, 0)
    hold(a, 0)
    settle(a)
    click(a, note, 1, 1)
    assert note in collect(a), "it was tuned, and played"
    way = _until(a, lambda: _memories(a, one)["liked_noteblock"] != "-", 12)
    away = math.floor(math.dist((one.pos[0], one.pos[1] + 0.36, one.pos[2]), (note[0] + 0.5, note[1] + 0.5, note[2] + 0.5)))
    assert way is not None and way - away in (0, 1), (way, away)
    assert [v[1][:2] for v in a.vibrations] == [("entity", one.id)] and a.vibrations[0][2] == away, a.vibrations
    assert int(_memories(a, one)["liked_noteblock_cooldown_ticks"]) in (599, 600), _memories(a, one)
    likes = _memories(a, one)["liked_noteblock"]
    # Another is not listened to.
    a.vibrations.clear()
    run_command(a, f"tp @s {x} {y} {z}")
    settle(a)
    click(a, second, 1, 2)
    assert second in collect(a)
    step_game(a, 12)
    assert not a.vibrations and _memories(a, one)["liked_noteblock"] == likes, (a.vibrations, _memories(a, one))
    # It has its speed again, and goes to the note block: all four lie there, and none by her who gave it the diamond.
    assert _allay_lie(a, "kDiamond") == []
    for attribute in ("movement_speed", "flying_speed"):
        run_command(a, f"attribute @e[tag=one,limit=1] minecraft:{attribute} base set 0.1")
    assert _until(a, lambda: sum(_allay_lie(a, "kDiamond")) == 4, 300) is not None, (one.pos, _brain(a, one), _allay_lie(a, "kDiamond"))
    assert all(math.dist(e.pos, (note[0] + 0.5, note[1] + 1.5, note[2] + 0.5)) < 4.5 for e in items_of(a, "kDiamond"))
    # Gone: it is forgotten as soon as it asks where to go.
    setblock(a, note, "stone")
    step_game(a, 3)
    assert _memories(a, one)["liked_noteblock"] == "-" and _memories(a, one)["liked_player"] == "Alice", _memories(a, one)


@test()
def allay_is_not_hurt_by_whom_it_likes(srv: Server):
    """The blows of who gave it what it holds do nothing to an allay (hurtServer: isLikedPlayer), anybody else's do; it has one
    point more every ten ticks (aiStep); and as it dies all it carries and what it holds falls, whoever killed it - but not what is
    under the curse of vanishing (dropEquipment)."""
    a, b = _allay_with_bob(srv)
    x, y, z = SPAWN[0] + 4, SPAWN[1] + 1, SPAWN[2]      # (as far as a hand reaches; from less than three blocks it would throw her all it has)
    likes = f'Brain:{{memories:{{{_allay_likes("Alice")}}}}}'
    one = _mob(a, "kAllay", f'summon allay {x} {y} {z} {{{ALLAY_STILL},Tags:["one"],Health:5f,{_allay_holds("diamond")},'
                            f'Inventory:[{{id:"minecraft:diamond",count:5}}],{likes}}}')
    health = lambda: float(_entity_tag(a, "@e[tag=one,limit=1]", "Health").rstrip("f"))
    step_game(a, 40)
    assert health() == 9.0, health()
    before = len(a.damage_events)
    a.send_together(("attack", varint(one.id)), ("punch",))
    settle(a, b)
    assert len(a.damage_events) == before and health() == 9.0, (a.damage_events[before:], health())
    strike(srv, a, b, one.id)
    (hit,) = a.damage_events[before:]
    bob = next(e.id for e in of_type(a, "kPlayer").values())
    assert (hit[0], hit[2]) == (one.id, bob) and health() == 8.0, (hit, health())
    run_command(a, "kill @e[tag=one]")
    settle(a)
    assert sorted(_allay_lie(a, "kDiamond")) == [1, 5], _allay_lie(a, "kDiamond")
    # ...and one whose item vanishes with it.
    _mob(a, "kAllay", f'summon allay {x} {y} {z + 3} {{{ALLAY_STILL},Tags:["cursed"],equipment:{{mainhand:{{id:"minecraft:iron_sword",count:1,'
                      'components:{"minecraft:enchantments":{"minecraft:vanishing_curse":1}}}},Inventory:[{id:"minecraft:emerald",count:2}]}')
    run_command(a, "kill @e[tag=cursed]")
    settle(a)
    assert _allay_lie(a, "kIronSword") == [] and _allay_lie(a, "kEmerald") == [2], (_allay_lie(a, "kIronSword"), _allay_lie(a, "kEmerald"))


@test()
def allay_goes_to_another_dimension_with_what_it_carries(srv: Server):
    """What it holds, what it carries, whom it likes, how long it cannot be doubled: there where it is sent to, too."""
    a, b = _allay_with_bob(srv)
    run_command(a, "tick unfreeze")
    srv.console("op Bob")
    srv.wait_log("Made Bob a server operator")
    pass_ticks((a, b), lambda got: b.permission_level == 4)
    b.order = []
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 40.5 90 40.5"))
    crossed(b, said=False)
    run_command(b, "fill 36 89 36 44 89 44 minecraft:stone")
    settle(a, b)        # (Alice, an operator too, is told of it)
    x, y, z = SPAWN
    _mob(a, "kAllay", f'summon allay {x + 3} {y + 1} {z} {{NoAI:1b,Tags:["goes"],{_allay_holds("diamond")},DuplicationCooldown:600000L,'
                      f'Inventory:[{{id:"minecraft:diamond",count:5}}],Brain:{{memories:{{{_allay_likes("Alice")}}}}}}}')
    reaches(a, "execute in minecraft:the_nether run tp @e[tag=goes] 40.5 91 43.5", (b,))
    pass_ticks((a, b), lambda _: bool(of_type(b, "kAllay")))
    (there,) = of_type(b, "kAllay").values()
    settle(a, b)
    assert there.equipment.get(0) == plain("kDiamond") and not _allay_can_duplicate(there), (there.equipment, there.data)
    assert _entity_tag(b, _dashed(there), "Inventory") == '[{count: 5, id: "minecraft:diamond"}]'
    assert 500000 < int(_entity_tag(b, _dashed(there), "DuplicationCooldown").rstrip("L")) < 600000
    kept = _entity_tag(b, _dashed(there), "Brain")
    assert "minecraft:liked_player" in kept and "[I; %d, %d, %d, %d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid("Alice"))) in kept, kept


@test()
def allay_takes_up_what_it_has_room_for(srv: Server):
    """An allay carries one stack: of what is more than that it takes what it has room for, and the rest lies on
    (InventoryCarrier.pickUpItem); what a tag says is more than a stack is a stack (SimpleContainer.setItem). It reaches a block up
    and down (Allay.getPickupReach: ITEM_PICKUP_REACH), and no further."""
    a = brain_start(srv)
    x, y, z = SPAWN[0] + 6, SPAWN[1], SPAWN[2]

    def beside(tag: str, dz: float, up: float, carried: int, lie: int) -> tuple:
        """One that holds a diamond, so far over the ground, and carries so many; and so many that lie under it."""
        e = _mob(a, "kAllay", f'summon allay {x} {y + up} {z + dz} {{{ALLAY_STILL},Tags:["{tag}"],{_allay_holds("diamond")}'
                 + (f',Inventory:[{{id:"minecraft:diamond",count:{carried}}}]' if carried else "") + "}")
        run_command(a, f'summon item {x} {y} {z + dz} {{Item:{{id:"minecraft:diamond",count:{lie}}}}}')
        return e, lambda: _entity_tag(a, f"@e[tag={tag},limit=1]", "Inventory")

    stack = lambda count: '[{count: %d, id: "minecraft:diamond"}]' % count
    nearly, nearly_has = beside("nearly", -4.0, 0.0, 62, 5)
    under, under_has = beside("under", 0.0, 1.1, 0, 7)
    over, over_has = beside("over", 4.0, 1.4, 0, 9)
    heavy, heavy_has = beside("heavy", 8.0, 0.0, 99, 11)
    assert nearly_has() == stack(62) and heavy_has() == stack(64), (nearly_has(), heavy_has())
    step_game(a, 4)
    assert (_allay_taken(a, nearly.id), nearly_has()) == (2, stack(64)), (_allay_taken(a, nearly.id), nearly_has())
    assert (_allay_taken(a, under.id), under_has()) == (7, stack(7)), (_allay_taken(a, under.id), under_has())
    assert (_allay_taken(a, over.id), over_has()) == (0, "[]") and _allay_taken(a, heavy.id) == 0, (over_has(), a.entity_log)
    # (By the server's count: a client takes what it is told was taken off what it shows, handleTakeItemEntity.)
    lie = sorted(int(_entity_tag(a, _dashed(e), "Item.count")) for e in items_of(a, "kDiamond"))
    assert lie == [3, 9, 11], lie


@test(gamemode="survival")
def allay_is_not_thrown_by_whom_it_likes(srv: Server):
    """A mace that comes down on a pig throws whoever stands about it (MaceItem.knockback) - but not an allay that likes who holds it
    (knockbackPredicate: isAlliedTo, which asks Allay.considersEntityAsAlly); another allay beside it is thrown."""
    a, b, _, _, pig = fight_start(srv, "mace")
    at = (SPAWN[0] + 2, SPAWN[1], SPAWN[2])
    x, y, z = PIG_AT
    # (Beside the pig, not behind it: that is where the pig itself is thrown, and it would push who stands there.)
    srv.console(f"summon allay {x + 2.0} {y} {z} {{{ALLAY_STILL},Brain:{{memories:{{{_allay_likes('Bob')}}}}}}}")
    settle(a, b, ticks=20)
    (likes,) = of_type(a, "kAllay").values()
    srv.console(f"summon allay {x} {y} {z - 2.0} {{{ALLAY_STILL}}}")
    settle(a, b, ticks=20)
    (other,) = (e for e in of_type(a, "kAllay").values() if e.id != likes.id)
    hold(b, 0)
    settle(a, b, ticks=45)      # (a mace's arm rests for a second and two thirds)
    mark, before = len(a.entity_log), likes.pos
    b.go(at[0], at[1] + 2.5, at[2], ground=False)
    settle(a, b, ticks=2)
    b.send_together(("move_player_pos", struct.pack(">dddB", at[0], at[1] + 0.5, at[2], 0)), ("attack", varint(pig)), ("punch",))
    settle(a, b, ticks=2)
    b.send("move_player_pos", struct.pack(">dddB", *at, 1))
    settle(a, b, ticks=6)
    assert a.damage_events[-1][:2] == (pig, mc.DAMAGE_TYPE["minecraft:mace_smash"]), a.damage_events
    east, up, south = thrown(a, other.id, mark)
    assert south < -0.5 and up > 0.5, (east, up, south)
    assert likes.pos == before and not [n for n in a.entity_log[mark:] if n[:2] == ("set_entity_motion", likes.id)], (likes.pos, before)


@test()
def allay_hears_a_jukebox_whatever_else_is_loud(srv: Server):
    """That a jukebox has stopped is told an allay (Allay.JukeboxListener) whatever else its player has just had everybody near hear:
    of so much noise in a tick the rest is heard by nobody, but an allay that was not told would dance on without music."""
    a, put, hit, hold_ = block_start(srv)
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    box, note = (8, -60, 13), (10, -60, 10)
    one = _mob(a, "kAllay", f'summon allay 8.5 -58.5 12 {{{ALLAY_STILL}}}')
    put(note, "note_block")
    put(box, "jukebox")
    hold_(1, "kMusicDisc13", 1)
    settle(a)
    hit(box)
    assert _until(a, lambda: _allay_dances(one), 25) is not None, one.data
    # Twelve hundred notes and the disc, in one burst: a burst of a thousand is what one player is heard of (Game::may_be_loud).
    hold_(4)
    settle(a)
    a.send_together(*(clicking(note, 1, 1000 + i) for i in range(1200)), clicking(box, 1, 2300))
    collect(a, ticks=8)
    assert len(items_of(a, "kMusicDisc13")) == 1, "the disc is out"
    step_game(a, 1)
    assert not _allay_dances(one), "it dances on"
