# SPDX-License-Identifier: GPL-3.0-or-later
# The parrot (src/server/mobs/mob_parrot.cpp), and who sits on a player's shoulders (src/server/mobs/shoulders.cpp).

PARROT_DATA = mc._constants("entities.hpp", "parrot")
PARROT_LEFT, PARROT_RIGHT = (mc._constants("entities.hpp", "player")[k] for k in ("kShoulderParrotLeft", "kShoulderParrotRight"))
# One that goes nowhere, on the ground or off it.
PARROT_STILL = 'attributes:[{id:"minecraft:movement_speed",base:0d},{id:"minecraft:flying_speed",base:0d}]'
PARROT_NEUTRAL, PARROT_PLAYERS = 6, 7       # SoundSource


def _parrot_owner(name: str) -> str:
    return "Owner:[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid(name)))


def _parrot_events(c: Client, e, since: int = 0) -> list:
    return [event for name, eid, event in c.entity_log[since:] if name == "entity_event" and eid == e.id]


def _parrot_shown(data: dict) -> tuple:
    """The variants of the two that sit on a player, left and right, by what a client was told of the player."""
    shown_as = [data.get(side) for side in (PARROT_LEFT, PARROT_RIGHT)]
    assert all(told is None or told[0] == mc.SERIALIZER["kOptionalUnsignedInt"] for told in shown_as), shown_as
    return tuple(told and told[1] for told in shown_as)


def _parrot_lands(a: Client, variant: int, tag: str = "one") -> str:
    """Alice's own parrot, made where she stands: a hundred ticks later it is on her shoulder, and no sooner. Its UUID."""
    x, y, z = a.feet
    one = _mob(a, "kParrot", f'summon parrot {x} {y} {z} {{{PARROT_STILL},{_parrot_owner("Alice")},Variant:{variant},Tags:["{tag}"]}}')
    step_game(a, 100)
    assert one.id in a.entities, "it sat down before its hundred ticks were over"
    assert _until(a, lambda: one.id not in a.entities, 4) is not None, (one.pos, a.feet)
    return _dashed(one)


@test()
def parrot_is_tamed_by_seeds_and_killed_by_a_cookie(srv: Server):
    """A parrot takes any seeds from any hand, one of them each time, and is heard to eat - by whoever gave them, too: one time in
    ten it is that player's (hearts, event 7), else there is smoke (6). Then it takes none; its owner's hand has it sit down and
    get up, a stranger's does nothing. A cookie kills it, whoever's it is (Parrot.mobInteract) - but not one that cannot be hurt, for
    who is not creative: that is poisoned. It has no young ones, whatever is given to it: its egg on it makes none."""
    a = wet_start(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    x, y, z = SPAWN
    one = _mob(a, "kParrot", f'summon parrot {x + 2} {y} {z} {{{PARROT_STILL},Variant:4,Tags:["one"]}}')
    assert one.data.get(PARROT_DATA["kVariant"]) == (mc.SERIALIZER["kInt"], 4), one.data
    step_game(a, 3)
    change_mode(a, "gamemode survival")
    b.expect("player_info_update")
    run_command(a, "give @s melon_seeds 64")
    run_command(a, "give @s wheat_seeds 64")
    left, slot = 128, 0
    EAT = mc.SOUND["kEntityParrotEat"]
    # (Of a hundred and twenty-eight none: one run in 700 000.)
    for _ in range(128):
        if left == 64:
            slot = 1
        hold(a, slot)
        mark, heard = len(a.entity_log), len(a.sounds)
        _use_on(a, one, None)
        left -= 1
        assert sum(stack[1] for stack in server_menu(a)[36:38] if stack) == left, (left, server_menu(a)[36:38])
        (event,) = _parrot_events(a, one, mark)
        assert [s[1] for s in a.sounds[heard:] if s[0] == EAT] == [PARROT_NEUTRAL], a.sounds[heard:]
        if event == 7:
            break
        assert event == 6, event
    else:
        raise AssertionError("nobody's still, after all her seeds")
    assert f'Owner:{_entity_tag(a, "@e[tag=one,limit=1]", "Owner")}'.replace(" ", "") == _parrot_owner("Alice")

    # ---- it is hers: it takes no more, and sits by her hand alone
    sits = lambda: _entity_tag(a, "@e[tag=one,limit=1]", "Sitting")        # noqa: E731
    assert sits() == "0b"
    for want in ("1b", "0b", "1b"):
        _use_on(a, one, None)
        assert sits() == want and sum(stack[1] for stack in server_menu(a)[36:38] if stack) == left
    settle(a, b)
    b.send("interact", mc.interact(one.id))
    settle(a, b)
    assert sits() == "1b"
    # ...and a blow has it up.
    run_command(a, "damage @e[tag=one,limit=1] 1")
    assert sits() == "0b"

    # ---- its egg on it
    run_command(a, "clear @s")
    run_command(a, "give @s parrot_spawn_egg 2")
    hold(a, 0)
    _use_on(a, one, None)
    assert len(of_type(a, "kParrot")) == 1 and server_menu(a)[36][1] == 2

    # ---- cookies
    run_command(a, "clear @s")
    run_command(a, "give @s cookie 3")
    safe = _mob(a, "kParrot", f'summon parrot {x - 2} {y} {z} {{{PARROT_STILL},Invulnerable:1b,Tags:["safe"]}}')
    _use_on(a, safe, None)
    assert _entity_tag(a, "@e[tag=safe,limit=1]", "active_effects[0].id") == '"minecraft:poison"'
    assert _entity_tag(a, "@e[tag=safe,limit=1]", "active_effects[0].duration") == "900" and server_menu(a)[36][1] == 2
    mark = len(a.entity_log)
    _use_on(a, one, None)
    assert _parrot_events(a, one, mark) == [3] and server_menu(a)[36][1] == 1, (_parrot_events(a, one, mark), server_menu(a)[36])
    step_game(a, 21)
    assert one.id not in a.entities and safe.id in a.entities


@test()
def parrot_sits_on_its_owners_shoulder(srv: Server):
    """A parrot that touches whom it belongs to sits down on the left shoulder, a hundred ticks after it was made (LandOnOwners
    ShoulderGoal, ServerPlayer.setEntityOnShoulder): it is no entity any more, everybody - the player too - is shown its colours, and
    it is a tag of the player's. A second one has the right shoulder, a third none. A hit within a second leaves them there; a second
    later any takes both off, one that hurts nobody too (Player.hurtServer): the same two, seven tenths of a block up, and hers.
    One that was told to sit does not come, nor one that is a stranger's, and none to who flies."""
    a = wet_start(srv)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    change_mode(a, "gamemode survival")
    b.expect("player_info_update")
    x, y, z = SPAWN
    a.send("move_player_pos", struct.pack(">dddB", x, y, z, 1))
    settle(a, b)
    shown_to_both = lambda: (settle(a, b), _parrot_shown(a.own_data), _parrot_shown(b.entities[a.entity_id].data))[1:]     # noqa: E731
    nobody = (None, None)
    assert shown_to_both() == (nobody, nobody)

    first = _parrot_lands(a, 3)
    assert shown_to_both() == ((3, None), (3, None)), (a.own_data, b.entities[a.entity_id].data)
    assert _entity_tag(a, "@s", "ShoulderEntityLeft.id") == '"minecraft:parrot"' and _entity_tag(a, "@s", "ShoulderEntityLeft.Variant") == "3"
    # (it sat down a tick or two ago)
    run_command(a, "damage @s 1")
    assert shown_to_both() == ((3, None), (3, None)) and not of_type(a, "kParrot")
    second = _parrot_lands(a, 0, "two")
    assert shown_to_both() == ((3, 0), (3, 0))
    third = _mob(a, "kParrot", f'summon parrot {x} {y} {z} {{{PARROT_STILL},{_parrot_owner("Alice")},Tags:["three"]}}')
    step_game(a, 110)
    assert third.id in a.entities and shown_to_both() == ((3, 0), (3, 0))
    run_command(a, "kill @e[tag=three]")

    # In peace: nought is what is left of the blow, which hurts her no more than that.
    run_command(a, "difficulty peaceful")
    cow = _mob(a, "kCow", f"summon cow {x + 6} {y} {z} {{NoAI:1b}}")
    had = a.health
    run_command(a, f"damage @s 5 minecraft:mob_attack by {_dashed(cow)}")
    # (...and what she lost before comes back by itself, in peace)
    assert a.health >= had and shown_to_both() == (nobody, nobody), (a.health, had, a.own_data)
    off = {_dashed(e): e for e in of_type(a, "kParrot").values()}
    assert set(off) == {first, second}, (set(off), first, second)
    for uuid, variant in ((first, 3), (second, 0)):
        e = off[uuid]
        assert math.dist(e.spawned[0], (x, y + 0.7, z)) < 1e-6, e.spawned
        assert e.data.get(PARROT_DATA["kVariant"], (0, 0))[1] == variant, e.data
        assert f'Owner:{_entity_tag(a, uuid, "Owner")}'.replace(" ", "") == _parrot_owner("Alice")
    assert "ShoulderEntity" not in shown(said_one(a, "data get entity @s")["with"][-1])
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)

    # ---- who does not come
    for tag in (f'{_parrot_owner("Alice")},Sitting:1b', _parrot_owner("Carol"), "Variant:1"):
        _mob(a, "kParrot", f"summon parrot {x} {y} {z} {{{PARROT_STILL},{tag}}}")
    step_game(a, 130)
    assert len(of_type(a, "kParrot")) == 3 and shown_to_both() == (nobody, nobody)
    run_command(a, "kill @e[type=!player]")
    step_game(a, 22)
    change_mode(a, "gamemode creative")
    a.send("player_abilities", b"\x02")
    _mob(a, "kParrot", f'summon parrot {x} {y} {z} {{{PARROT_STILL},{_parrot_owner("Alice")}}}')
    step_game(a, 130)
    assert len(of_type(a, "kParrot")) == 1
    a.send("player_abilities", b"\x00")
    assert _until(a, lambda: not of_type(a, "kParrot"), 4) is not None


@test()
def parrot_leaves_the_shoulder_in_water_in_snow_in_the_air_and_in_a_fall(srv: Server):
    """What takes a parrot off a shoulder beside a hit (ServerPlayer.handleShoulderEntities): water, powder snow, flying, a fall of
    more than half a block - and not one of less -; and being a spectator."""
    a = wet_start(srv)
    x, y, z = SPAWN
    fx, fy, fz = (math.floor(v) for v in SPAWN)

    def stands(up: float = 0.0, ground: bool = True) -> None:
        a.send("move_player_pos", struct.pack(">dddB", x, y + up, z, ground))
        settle(a)

    def falls() -> None:
        stands(1.2, False)
        stands(0.8, False)
        assert _parrot_shown(a.own_data) == (2, None), "four tenths of a block are no fall"
        stands(0.4, False)

    def spectates() -> None:
        change_mode(a, "gamemode spectator")

    reasons = {"water": lambda: setblock(a, (fx, fy, fz), "water"), "powder snow": lambda: setblock(a, (fx, fy, fz), "powder_snow"),
               "flying": lambda: a.send("player_abilities", b"\x02"), "a fall": falls, "a spectator": spectates}
    for reason, does in reasons.items():
        stands()
        uuid = _parrot_lands(a, 2)
        step_game(a, 21)
        settle(a)
        assert _parrot_shown(a.own_data) == (2, None), (reason, a.own_data)
        does()
        settle(a)
        assert _parrot_shown(a.own_data) == (None, None), (reason, a.own_data)
        assert [_dashed(e) for e in of_type(a, "kParrot").values()] == [uuid], reason
        a.send("player_abilities", b"\x00")
        setblock(a, (fx, fy, fz), "air")
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)


@test()
def parrot_on_a_shoulder_goes_where_its_owner_goes(srv: Server):
    """Who sits on a player is kept with the player (ShoulderEntityLeft): it is there when the player comes back, shown to who sees
    them come; it goes into another dimension with them, and is an entity of that one when it is taken off there."""
    a = wet_start(srv)
    x, y, z = SPAWN
    a.send("move_player_pos", struct.pack(">dddB", x, y, z, 1))
    settle(a)
    uuid = _parrot_lands(a, 1)
    a.close()
    srv.wait_log("Alice left")
    b = srv.client()
    join(b, "Bob")
    b.send("player_loaded")
    settle(b)
    assert not of_type(b, "kParrot")
    a = srv.client()
    join(a, "Alice")
    b.expect("player_info_update")
    a.send("player_loaded")
    settle(a, b)
    (seen,) = of_type(b, "kPlayer").values()
    assert _parrot_shown(seen.data) == (1, None) and _parrot_shown(a.own_data) == (1, None), (seen.data, a.own_data)
    assert _entity_tag(a, "@s", "ShoulderEntityLeft.Variant") == "1"

    cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 70 8.5")
    a.send("player_loaded")
    settle(a)
    assert _entity_tag(a, "@s", "ShoulderEntityLeft.Variant") == "1" and _parrot_shown(a.own_data) == (1, None), a.own_data
    assert not of_type(a, "kParrot")
    # (A second since it sat down has long been over, by the clock of either dimension.)
    step_game(a, 21)
    change_mode(a, "gamemode spectator")
    settle(a)
    assert [_dashed(e) for e in of_type(a, "kParrot").values()] == [uuid] and _parrot_shown(a.own_data) == (None, None)


@test()
def parrot_says_what_the_monsters_near_it_say(srv: Server):
    """A parrot does the monsters within twenty blocks of it, softly, now and then (Parrot.imitateNearbyMobs: a draw in eight hundred a
    tick) - one that does not think, too -; not one that is silent, nor what is no monster, nor one that is farther off; and a silent
    parrot says nothing. It is as loud as that alone: 0.7."""
    a = wet_start(srv)
    run_command(a, "difficulty normal")
    run_command(a, "time set 18000")
    x, y, z = SPAWN
    ids = {mc.SOUND_IDS[f"entity.parrot.imitate.{kind}"]: kind for kind in ("zombie", "creeper", "spider", "blaze")}
    for i in range(30):
        _mob(a, "kParrot", f"summon parrot {x - 6 + i % 6} {y} {z - 3 + i // 6} {{NoAI:1b}}")
    run_command(a, f"summon zombie {x + 4} {y} {z} {{NoAI:1b,PersistenceRequired:1b}}")
    run_command(a, f"summon creeper {x + 4} {y} {z + 3} {{NoAI:1b,Silent:1b,PersistenceRequired:1b}}")
    run_command(a, f"summon blaze {x + 4} {y} {z + 26} {{NoAI:1b,PersistenceRequired:1b}}")
    # (Of thirty in five hundred ticks: nineteen times, half of them of the silent one. None: one run in ten thousand.)
    mark = len(a.heard)
    step_game(a, 500)
    said = [(ids[s[0]], s[1], round(s[3], 2)) for s in a.heard[mark:] if s[0] in ids and round(s[3], 2) != 1.0]
    assert set(said) == {("zombie", PARROT_NEUTRAL, 0.7)}, said
    run_command(a, "kill @e[type=parrot]")
    step_game(a, 22)
    for i in range(30):
        _mob(a, "kParrot", f"summon parrot {x - 6 + i % 6} {y} {z - 3 + i // 6} {{NoAI:1b,Silent:1b}}")
    mark = len(a.heard)
    step_game(a, 500)
    assert not [s for s in a.heard[mark:] if s[0] in ids], a.heard[mark:]


@test()
def parrot_flies_to_a_tree(srv: Server):
    """A parrot that wanders would rather sit in a tree (Parrot.ParrotWanderGoal): with a log near it, and nothing on that, that is
    where it is after a while. And it goes after any other mob, to within three blocks of it (FollowMobGoal)."""
    a = monster_start(srv)
    x, y, z = SPAWN
    fx, fy, fz = (math.floor(v) for v in SPAWN)
    log = (fx + 5, fy + 3, fz)
    setblock(a, log, "oak_log")
    one = _mob(a, "kParrot", f"summon parrot {x + 3} {y} {z} {{PersistenceRequired:1b}}")
    there = lambda: math.dist(one.pos, (log[0] + 0.5, log[1] + 1.0, log[2] + 0.5)) < 1.0        # noqa: E731
    # (One look in sixty, of every second tick; and it lands beside it now and then.)
    assert _until(a, there, 1500) is not None, one.pos
    run_command(a, "kill @e[type=parrot]")
    step_game(a, 22)
    # A cow that stands, six blocks off: it is by it within a few looks.
    _mob(a, "kCow", f"summon cow {x} {y} {z + 6} {{{NO_SPEED}}}")
    one = _mob(a, "kParrot", f"summon parrot {x} {y} {z} {{PersistenceRequired:1b}}")
    assert _until(a, lambda: "FollowMobGoal" in _running(a, one), 60) is not None, _running(a, one)
    assert _until(a, lambda: math.dist(one.pos, (x, y, z + 6)) < 3.6, 200) is not None, one.pos
