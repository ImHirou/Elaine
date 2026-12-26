# SPDX-License-Identifier: GPL-3.0-or-later
# The game rules players, portals, fluids and chunks go by (src/server/game_rules.hpp), each in both its states; what a mob goes by is
# rules.py's.

RULES_MORE_MADE = {"advance_time": "true", "allow_entering_nether_using_portals": "true", "drowning_damage": "true",
                   "ender_pearls_vanish_on_death": "true", "fall_damage": "true", "fire_damage": "true", "freeze_damage": "true",
                   "global_sound_events": "true", "immediate_respawn": "false", "keep_inventory": "false", "lava_source_conversion": "false",
                   "max_block_modifications": "32768", "max_command_forks": "65536", "players_nether_portal_creative_delay": "0",
                   "players_nether_portal_default_delay": "80", "reduced_debug_info": "false", "respawn_radius": "10",
                   "spectators_generate_chunks": "true", "spread_vines": "true", "water_source_conversion": "true"}


def _more_rule(a: Client, name: str, value, *others: Client) -> None:
    said = types(a, f"gamerule minecraft:{name} {value}", *others)
    assert said == [tr("commands.gamerule.set", name, str(value))], said


def _more_start(srv: Server) -> tuple:
    """Alice, an operator, and Bob, who is loaded and stands two blocks east of her."""
    a, b, _, _ = hurt_start(srv)
    return a, b


def _more_in_the_nether(a: Client, b: Client, at: str = "8.5 70 8.5") -> None:
    """Bob is sent to the nether, which is empty, and has loaded it."""
    b.order = []
    a.send("chat_command", mc.mc_str(f"execute in minecraft:the_nether run tp Bob {at}"))
    crossed(b, said=False)
    b.order = None
    b.send("player_loaded")
    hears(4, a, b)
    a.mark_chat_read()


def _more_dies(a: Client, b: Client) -> None:
    """Bob is killed, and lies there."""
    a.send("chat_command", mc.mc_str("kill Bob"))
    hears_until(lambda: b.death_message is not None, a, b, ticks=400, what="Bob's death")
    hears(2, a, b)
    a.mark_chat_read()


def _more_comes_back(a: Client, b: Client) -> tuple:
    """...and asks to come back: where that is."""
    at = come_back(b)["teleport"]["pos"]
    b.send("player_loaded")
    hears(4, a, b)
    return at


@test()
def rules_more_are_as_vanilla_makes_them():
    """Each of these rules is as vanilla makes it until somebody says otherwise, is not set to what it is, nor to what it may not
    be; a setting (--respawn-radius) says what one is until then, and what was said by the command stands over it when the world
    is opened again."""
    world = tempfile.mkdtemp(prefix="world-rules-more-")
    srv = None
    try:
        srv = Server(EXE, world=world, respawn_radius=None)
        a = srv.client()
        join(a, "Alice")
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        for name, value in RULES_MORE_MADE.items():
            assert said_one(a, f"gamerule minecraft:{name}") == tr("commands.gamerule.query", name, value)
            assert said_one(a, f"gamerule {name} {value}") == failure(tr("commands.gamerule.not_set", name, value))
        for line in ("gamerule max_block_modifications 0", "gamerule respawn_radius -1", "gamerule max_command_forks -1",
                     "gamerule players_nether_portal_default_delay -1"):
            assert types(a, line)[0].get("translate") != "commands.gamerule.set", line       # (it is red, and wrapped)
        _more_rule(a, "respawn_radius", 3)
        _more_rule(a, "keep_inventory", "true")
        _more_rule(a, "max_block_modifications", 1)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = Server(EXE, world=world)      # (--respawn-radius=0)
        a = srv.client()
        join(a, "Alice")
        a.send("player_loaded")
        settle(a)
        make_op(srv, a, "Alice")
        for name, value in {**RULES_MORE_MADE, "respawn_radius": "3", "keep_inventory": "true", "max_block_modifications": "1"}.items():
            assert said_one(a, f"gamerule minecraft:{name}") == tr("commands.gamerule.query", name, value)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def rules_more_time_stands_still(srv: Server):
    """advance_time off: everybody, in the nether too, is told all the clocks there are, each of them at no rate (createFullSyncPacket),
    and the day stays where it is while the level's own ticks go on; on again: the same, at the rate they had, and it goes on."""
    a, b = _more_start(srv)
    _more_in_the_nether(a, b)
    every = set(a.clocks)
    assert every and {c[2] for c in a.clocks.values()} == {1.0}, a.clocks

    def told(value: str) -> list:
        marks = [len(c.time_log) for c in (a, b)]
        _more_rule(a, "advance_time", value, b)
        full = lambda c, mark: [clocks for _, clocks in c.time_log[mark:] if set(clocks) == every]     # noqa: E731
        hears_until(lambda: all(full(c, mark) for c, mark in zip((a, b), marks)), a, b, ticks=400, what="told of the clocks")
        return [{c[2] for c in full(c, mark)[0].values()} for c, mark in zip((a, b), marks)]
    assert told("false") == [{0.0}, {0.0}]
    day, ticks = types(a, "time query time", b), types(a, "time query gametime", b)
    hears(30, a, b)
    assert types(a, "time query time", b) == day and types(a, "time query gametime", b) != ticks, day
    assert told("true") == [{1.0}, {1.0}]
    hears(30, a, b)
    assert types(a, "time query time", b) != day


@test()
def rules_more_nobody_enters_the_nether(srv: Server):
    """allow_entering_nether_using_portals off: an armor stand and a player who stand in a portal stay where they are - though the
    portal on the other side is made, which is looked for before the rule is asked (Entity.handlePortal) -; out of the nether the
    way is free. On again: she goes through, to the one that was made."""
    a, b = _more_start(srv)
    _more_in_the_nether(a, b, "5.5 90 24.5")
    _more_rule(a, "allow_entering_nether_using_portals", "false", b)
    types(a, "tp @s 44.5 -60 44.5", b)
    types(a, "fill 40 -61 40 43 -57 40 minecraft:obsidian", b)
    types(a, "fill 41 -60 40 42 -58 40 minecraft:air", b)
    types(a, "setblock 41 -60 40 minecraft:fire", b)
    assert a.block_at((42, -58, 40)) == mc.BLOCK["kNetherPortal"]
    types(a, 'summon armor_stand 41.5 -60 40.5 {Invulnerable:1b}', b)
    hears_until(lambda: b.block_at((4, 70, 5)) == mc.BLOCK["kNetherPortal"], a, b, ticks=600, what="the portal on the other side")
    hears(10, a, b)
    assert of_type(a, "kArmorStand") and not of_type(b, "kArmorStand")
    types(a, "tp @s 42.0 -60 40.5", b)
    hears(20, a, b)
    assert a.respawns == [], a.respawns
    # ---- on again, and out of the portal for longer than it lets her be: in she goes.
    types(a, "tp @s 44.5 -60 44.5", b)
    _more_rule(a, "allow_entering_nether_using_portals", "true", b)
    hears(14, a, b)
    a.send("chat_command", mc.mc_str("tp @s 42.0 -60 40.5"))
    went = by_portal(a, (b,))
    assert went["respawn"]["dimension"] == "minecraft:the_nether" and went["teleport"]["pos"] == (5.0, 70.0, 5.5), went
    a.send("player_loaded")
    hears(4, a, b)
    # ---- off: home is no nether.
    a.mark_chat_read()
    _more_rule(a, "allow_entering_nether_using_portals", "false", b)
    types(a, "tp @s 5.0 70 6.5", b)
    hears(14, a, b)
    a.send("chat_command", mc.mc_str("tp @s 5.0 70 5.5"))
    assert by_portal(a, (b,))["respawn"]["dimension"] == "minecraft:overworld"


@test(gamemode="survival")
def rules_more_a_portal_waits_as_long_as_it_is_told(srv: Server):
    """players_nether_portal_default_delay and .._creative_delay: how many ticks a nether portal has somebody stand in it - each asks
    the one of its game mode, and of none it takes them with the first (counted as a_nether_portal_takes_a_player_in_the_tick_
    behind_its_time counts them)."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    run_command(a, "fill 10 -61 12 13 -57 12 obsidian")
    run_command(a, "fill 11 -60 12 12 -58 12 air")
    assert run_command(a, "setblock 11 -60 12 fire")["blocks"].get((11, -60, 12)) == mc.BLOCK["kNetherPortal"]

    def ticks_in_it(furnace: tuple) -> int:
        run_command(a, "tp @s 11.5 -60 9.5")
        told_every_tick(a, a, furnace)
        a.send("chat_command", mc.mc_str("tp @s 12.0 -60 12.5"))
        went = by_portal(a, ticks=200)
        assert went["respawn"]["dimension"] == "minecraft:the_nether", went["respawn"]
        a.send("player_loaded")
        ticks = ticks_in(went["order"][went["order"].index("player_position"):went["order"].index("respawn")])
        settle(a)
        cross_over(a, "execute in minecraft:overworld run tp @s 11.5 -60 9.5")
        a.send("player_loaded")
        settle(a, ticks=14)
        return ticks

    _more_rule(a, "players_nether_portal_creative_delay", 40)
    _more_rule(a, "players_nether_portal_default_delay", 5)
    assert ticks_in_it((9, -60, 10)) == 1 + 5 + 1
    _more_rule(a, "players_nether_portal_default_delay", 0)
    assert ticks_in_it((14, -60, 10)) == 1 + 1
    change_mode(a, "gamemode creative")
    _more_rule(a, "players_nether_portal_creative_delay", 3)
    assert ticks_in_it((9, -60, 8)) == 1 + 3 + 1


@test()
def rules_more_of_what_hurts_a_player(srv: Server):
    """drowning_damage, fall_damage, fire_damage, freeze_damage (Player.isInvulnerableTo): off, that kind of hurt - its tag's - is none
    to a player, and the other three are; nor is a pig spared by it."""
    a, b = _more_start(srv)
    types(a, "gamemode survival Bob", b)
    types(a, f"summon pig 14.5 -60 14.5 {{Health:200f,attributes:[{{id:\"minecraft:max_health\",base:200d}},{NO_SPEED_ATTRIBUTE}]}}", b)
    kinds = {"drowning_damage": "drown", "fall_damage": "stalagmite", "fire_damage": "in_fire", "freeze_damage": "freeze"}

    def hurt(whom: str, kind: str) -> bool:
        (said,) = types(a, f"damage {whom} 1 minecraft:{kind}", b, ticks=12)      # (...and nothing hurts it again for ten)
        if said == failure(tr("commands.damage.invulnerable")):
            return False
        assert said["translate"] == "commands.damage.success", said
        return True
    for rule in kinds:
        _more_rule(a, rule, "false", b)
        was = b.health
        assert [hurt("Bob", kind) for kind in kinds.values()] == [other != rule for other in kinds], rule
        assert b.health == was - 3.0, (rule, was, b.health)
        assert hurt("@e[type=pig,limit=1,distance=..30]", kinds[rule]), rule
        _more_rule(a, rule, "true", b)
        assert hurt("Bob", kinds[rule]), rule
        types(a, "effect give Bob instant_health 1 4", b)
        assert b.health == 20.0


@test()
def rules_more_who_dies_keeps_what_it_carries(srv: Server):
    """keep_inventory: who dies drops nothing, no experience either (Player.dropEquipment, getBaseExperienceReward), and comes back with
    all of it, what would vanish and its levels too - and its armour counts, which is on a new player (detectEquipmentUpdates). Off: all
    falls but what vanishes, and it comes back with nothing. The rule is asked once more by who comes back (restoreFrom): said
    in between, it saves the levels of one whose things have fallen."""
    a, b = _more_start(srv)
    types(a, "gamemode survival Bob", b)
    types(a, "tp @s 8.5 -60 24.5", b)       # (away from what falls)

    def fitted() -> list:
        for line in ("clear Bob", "give Bob dirt 3", 'give Bob diamond_sword[enchantments={"minecraft:vanishing_curse":1}]',
                     "item replace entity Bob armor.chest with diamond_chestplate", "experience set Bob 7 levels"):
            types(a, line, b)
        has = list(server_menu(b))
        assert [i for i, s in enumerate(has) if s] == [6, 36, 37], has
        return has
    lies = lambda: sorted(e.data[D_ITEM][1][0] for e in of_type(a, "kItem").values())      # noqa: E731
    armor = lambda: types(a, "attribute Bob minecraft:armor get", b)[0]["with"][2]          # noqa: E731

    _more_rule(a, "keep_inventory", "true", b)
    has = fitted()
    assert armor() == 8.0, armor()
    _more_dies(a, b)
    assert lies() == [] and not of_type(a, "kExperienceOrb")
    _more_comes_back(a, b)
    assert server_menu(b) == has and b.xp[2] == 7, (b.slots, b.xp)
    assert armor() == 8.0, armor()

    _more_rule(a, "keep_inventory", "false", b)
    _more_dies(a, b)
    assert lies() == sorted([I["kDirt"], I["kDiamondChestplate"]]) and of_type(a, "kExperienceOrb"), lies()
    types(a, "kill @e[type=!player,distance=..60]", b)
    _more_comes_back(a, b)
    assert server_menu(b) == [None] * 46 and b.xp[2] == 0, (b.slots, b.xp)
    assert armor() == 0.0, armor()

    fitted()
    _more_dies(a, b)
    types(a, "kill @e[type=!player,distance=..60]", b)
    _more_rule(a, "keep_inventory", "true", b)
    _more_comes_back(a, b)
    assert server_menu(b) == [None] * 46 and b.xp[2] == 7, (b.slots, b.xp)

    # ---- it dies in the nether, and comes back in the overworld with all of it
    has = fitted()
    _more_in_the_nether(a, b)
    _more_dies(a, b)
    b.send("client_command", varint(0))
    home = by_portal(b, (a,))
    assert home["respawn"]["dimension"] == "minecraft:overworld" and home["teleport"]["pos"] == SPAWN, home
    b.send("player_loaded")
    hears(4, a, b)
    assert server_menu(b) == has and b.xp[2] == 7 and armor() == 8.0, (b.slots, b.xp)


@test()
def rules_more_a_client_is_told_of(srv: Server):
    """immediate_respawn (game event 11: no death screen) and reduced_debug_info (entity events 22 and 23 of one's own player): who is
    here is told as they are set, and who comes with its `login`."""
    a, b = _more_start(srv)
    came = []

    def comes() -> tuple:
        c = srv.client()
        came.append(join(c, f"Guest{len(came)}")["login"])
        c.close()
        srv.wait_log(f"Guest{len(came) - 1} left the game")
        hears(2, a, b)
        return came[-1]["reduced_debug"], came[-1]["respawn_screen"]

    def told(rule: str, value: str) -> tuple:
        """Of the rule: the game events of Bob's client, and the entity events of its player."""
        mark, events = len(b.entity_log), []
        a.send("chat_command", mc.mc_str(f"gamerule {rule} {value}"))
        hears(6, a, b, events=events)       # (Alice's too)
        assert a.said() and a.said()[-1] == tr("commands.gamerule.set", rule, value), a.said()
        return events, [what for name, eid, what in b.entity_log[mark:] if name == "entity_event" and eid == b.entity_id]

    assert comes() == (False, True)
    assert told("immediate_respawn", "true") == ([(11, 1.0)] * 2, [])
    assert told("reduced_debug_info", "true") == ([], [22])
    assert comes() == (True, False)
    assert told("immediate_respawn", "false") == ([(11, 0.0)] * 2, [])
    assert told("reduced_debug_info", "false") == ([], [23])
    assert comes() == (False, True)


@test()
def rules_more_pearls_outlive_who_threw_them(srv: Server):
    """ender_pearls_vanish_on_death off: a pearl whose owner dies is still there, whichever dimension that one died in; and gone as the
    rule is on again while the owner lies dead (ThrownEnderpearl.tick asks with each of its ticks)."""
    a, b = _more_start(srv)
    owner = ",".join(map(str, struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid("Bob")))))
    for nether in (False, True):
        if nether:
            _more_in_the_nether(a, b)
        _more_rule(a, "ender_pearls_vanish_on_death", "false", b)
        types(a, f"summon ender_pearl 4.5 -50 4.5 {{Owner:[I;{owner}],LeftOwner:1b,NoGravity:1b}}", b)
        assert len(of_type(a, "kEnderPearl")) == 1
        _more_dies(a, b)
        hears(20, a, b)
        assert len(of_type(a, "kEnderPearl")) == 1, nether
        a.mark_chat_read()
        _more_rule(a, "ender_pearls_vanish_on_death", "true", b)
        hears_until(lambda: not of_type(a, "kEnderPearl"), a, b, ticks=400, what="the pearl gone")
        if not nether:
            _more_comes_back(a, b)


@test()
def rules_more_who_hears_a_wither(srv: Server):
    """global_sound_events: a wither that has gathered its strength is heard by everybody, in every dimension (level event 1023, a
    global one); without the rule by who is within sixty-four blocks of it, and by an event like any other."""
    a, b = _more_start(srv)
    _more_in_the_nether(a, b)
    _more_rule(a, "mob_griefing", "false", b)
    for everywhere in (True, False):
        if not everywhere:
            _more_rule(a, "global_sound_events", "false", b)
        marks = [len(c.level_events) for c in (a, b)]
        heard = lambda i: [e for e in (a, b)[i].level_events[marks[i]:] if e[0] == 1023]     # noqa: E731
        types(a, f"summon wither 30.5 -60 8.5 {{{NO_SPEED},Invul:5}}", b)
        hears_until(lambda: heard(0) and (heard(1) or not everywhere), a, b, ticks=400, what="the wither")
        hears(20, a, b)
        assert [(e[0], e[2], e[3]) for e in heard(0)] == [(1023, 0, everywhere)], heard(0)
        assert len(heard(1)) == everywhere, heard(1)
        types(a, "kill @e[type=wither,distance=..60]", b)
        a.mark_chat_read()


@test()
def rules_more_which_fluids_make_sources(srv: Server):
    """water_source_conversion and lava_source_conversion, said while the server runs: between two sources of a fluid that converts there
    is a third, and between two of one that does not it flows."""
    a = wet_start(srv)

    def between(x: int, fluid: str, ticks: int) -> int:
        for dx in (0, 2):
            types(a, f"setblock {x + dx} -60 12 {fluid}")
        step_game(a, ticks)
        state = a.block_at((x + 1, -60, 12)) - mc.BLOCK["kWater" if fluid == "water" else "kLava"]
        types(a, f"fill {x - 8} -60 4 {x + 10} -60 20 air")
        return state
    assert between(-8, "water", 12) == 0
    assert between(0, "lava", 65) == 2, "(lava falls by two a block where it is not fast)"
    _more_rule(a, "water_source_conversion", "false")
    _more_rule(a, "lava_source_conversion", "true")
    assert between(8, "water", 12) == 1
    assert between(16, "lava", 65) == 0


@test()
def rules_more_how_many_blocks_a_line_may_change(srv: Server):
    """max_block_modifications: /fill refuses an area of more blocks than that, and says how many there may be."""
    a, _ = _more_start(srv)
    _more_rule(a, "max_block_modifications", 9)
    assert said_one(a, "fill 10 -60 10 12 -60 12 stone") == tr("commands.fill.success", 9)
    assert said_one(a, "fill 10 -59 10 14 -59 11 stone") == failure(tr("commands.fill.toobig", 9, mc.Long(10)))
    _more_rule(a, "max_block_modifications", 40000)
    assert said_one(a, "fill -16 -50 -16 15 -18 15 stone", ticks=12) == tr("commands.fill.success", 32 * 32 * 33)


@test(respawn_radius=None)
def rules_more_where_somebody_appears(srv: Server):
    """respawn_radius (PlayerSpawnFinder): who is new, and who comes back with no place of their own, stands within ten blocks of the
    world's spawn, now here and now there. Of one block about it: on the one column of the nine that has room, whoever comes; on what
    lies on the spawn itself where none has. Of none: on the spawn. And where nobody has been: the chunks are waited for."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    came = []

    def appears() -> tuple:
        """Somebody comes for the first time, and goes: where they stood."""
        name = f"Guest{len(came)}"
        c = srv.client()
        came.append(join(c, name)["teleport"]["pos"])
        c.close()
        srv.wait_log(f"{name} left the game")
        hears(2, a)
        a.mark_chat_read()
        return came[-1]

    def dies() -> tuple:
        a.send("chat_command", mc.mc_str("kill @s"))
        hears_until(lambda: a.death_message is not None, a, ticks=400, what="her death")
        at = come_back(a)["teleport"]["pos"]
        a.send("player_loaded")
        hears(3, a)
        a.mark_chat_read()
        return at
    where = [appears() for _ in range(8)] + [dies() for _ in range(4)]
    assert all(abs(x - 8.5) <= 10 and y == -60.0 and abs(z - 8.5) <= 10 and x % 1 == z % 1 == 0.5 for x, y, z in where), where
    assert len(set(where)) > 1, where       # (one in 441 to the eleventh, that all are the same)
    # ---- no column whose ground has something on it (noCollisionNoLiquid): half a block is enough.
    _more_rule(a, "respawn_radius", 1)
    types(a, "fill 7 -60 7 9 -60 9 stone_slab")
    types(a, "setblock 9 -60 7 air")
    assert {appears() for _ in range(4)} | {dies() for _ in range(3)} == {(9.5, -60.0, 7.5)}, came
    types(a, "setblock 9 -60 7 stone_slab")
    assert (appears(), dies()) == ((8.5, -59.0, 8.5),) * 2
    # ---- the spawn's own column, and nothing else
    types(a, "fill 7 -60 7 9 -60 9 air")
    _more_rule(a, "respawn_radius", 0)
    assert {appears() for _ in range(3)} | {dies()} == {(8.5, -60.0, 8.5)}, came
    # ---- far from anything that is loaded
    _more_rule(a, "respawn_radius", 10)
    types(a, "setworldspawn 4000 -60 -7000")
    for x, y, z in [appears() for _ in range(3)] + [dies()]:
        assert abs(x - 4000.5) <= 10 and y == -60.0 and abs(z + 6999.5) <= 10, (x, y, z)


@test()
def rules_more_nothing_is_made_for_who_watches(srv: Server):
    """spectators_generate_chunks off (ChunkMap.skipPlayer): a spectator who goes where nobody is has no chunk about it - and those that
    are there once somebody else has come; on again, it has all of its view. Nobody but a spectator is passed over."""
    a, b = _more_start(srv)
    types(a, "gamemode spectator Bob", b)
    _more_rule(a, "spectators_generate_chunks", "false", b)
    types(a, "tp Bob 1000.5 -60 1000.5", b)
    hears_until(lambda: b.chunk_center == (62, 62), a, b, ticks=400, what="Bob's view")
    hears(60, a, b)
    assert not b.chunks, sorted(b.chunks)
    # (Hers is the same view, and the chunks about it are there for the sake of its own.)
    types(a, "tp @s 1000.5 -60 1000.5", b)
    a.sync_chunks(2, (62, 62))
    b.sync_chunks(2, (62, 62))
    types(a, "tp Bob 3000.5 -60 1000.5", b)
    hears(60, a, b)
    assert b.chunk_center == (187, 62) and not b.chunks, sorted(b.chunks)
    _more_rule(a, "spectators_generate_chunks", "true", b)
    b.sync_chunks(2, (187, 62))
    # ---- off once more, and he is no spectator
    _more_rule(a, "spectators_generate_chunks", "false", b)
    types(a, "tp Bob 5000.5 -60 1000.5", b)
    hears(60, a, b)
    assert not b.chunks, sorted(b.chunks)
    types(a, "gamemode creative Bob", b)
    b.sync_chunks(2, (312, 62))


@test(random_tick_speed=4096, simulation_distance=2)
def rules_more_vines_stay_as_they_are(srv: Server):
    """spread_vines off: a vine that hangs in the open hangs there as it was, however often it is ticked; on again it grows down
    (VineBlock.randomTick)."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    _more_rule(a, "spread_vines", "false")
    types(a, "setblock 8 -50 12 stone")
    types(a, "setblock 8 -50 11 vine[south=true]")
    vine = a.block_at((8, -50, 11))
    about = [(x, y, z) for x in (7, 8, 9) for y in (-52, -51, -50, -49) for z in (10, 11, 12, 13)]
    was = {at: a.block_at(at) for at in about}
    assert vine != AIR
    hears(200, a)
    assert {at: a.block_at(at) for at in about} == was
    _more_rule(a, "spread_vines", "true")
    hears_until(lambda: a.block_at((8, -51, 11)) not in (AIR, None), a, ticks=4000, what="a vine under it")


@test()
def rules_more_a_sound_is_played_in_one_level(srv: Server):
    """/playsound, of whoever it names: who is in another dimension than the source hears nothing, and is not counted
    (PlaySoundCommand: "if (player.level() == level)")."""
    a, b = _more_start(srv)
    _more_in_the_nether(a, b)
    mark = len(b.sounds)
    harp = "minecraft:block.note_block.harp"
    # (By a least volume whoever is too far away would hear it as well.)
    assert reaches(a, f"playsound {harp} master @a ~ ~ ~ 1 1 1", (b,)) == [tr("commands.playsound.success.single", harp, player_name("Alice"))]
    a.mark_chat_read()
    assert reaches(a, f"playsound {harp} master Bob ~ ~ ~ 1 1 1", (b,)) == [failure(tr("commands.playsound.failed"))]
    hears(4, a, b)
    assert b.sounds[mark:] == [], b.sounds[mark:]


@test()
def rules_more_are_set_on_a_screen(srv: Server):
    """The screen of the game rules (client_command 2, game_rule_values, set_game_rule): an operator is told every rule there is, by its
    name and as a text, and what it sets is set - every operator reads of it, and so does the nether's game; what is no rule, or what a
    rule may not be, is passed over. Of who is no operator nothing is answered, and nothing is taken."""
    a, b = _more_start(srv)

    def asks(c: Client) -> dict | None:
        c.send("client_command", varint(2))
        c.send("ping_request", struct.pack(">q", 0x6A3E))
        told = None
        while (got := c.recv())[0] != "pong_response":
            if got[0] == "game_rule_values":
                r = got[1]
                told = {r.str(): r.str() for _ in range(r.varint())}
                r.done()
        return told

    def sets(c: Client, **rules: str) -> list:
        """...and what Alice reads of it."""
        mark = len(a.chat)
        c.send("set_game_rule", varint(len(rules)) + b"".join(mc.mc_str(name.replace("__", ":")) + mc.mc_str(value)
                                                             for name, value in rules.items()))
        hears(4, a, b)
        said = a.said(mark)
        a.mark_chat_read()
        return said
    every = asks(a)
    want = {"minecraft:" + name: value for name, value in {**RULES_MORE_MADE, "respawn_radius": "0"}.items()}
    assert {name: every.get(name) for name in want} == want and every["minecraft:max_entity_cramming"] == "24", every
    assert asks(b) is None and sets(b, minecraft__pvp="false") == []
    said = sets(a, minecraft__keep_inventory="true", minecraft__respawn_radius="7", minecraft__no_such="true", minecraft__pvp="no",
                minecraft__max_block_modifications="0", minecraft__fall_damage="true")
    # (What a rule is already is set all the same, and said.)
    assert said == [tr("commands.gamerule.set", "keep_inventory", "true"), tr("commands.gamerule.set", "respawn_radius", "7"),
                    tr("commands.gamerule.set", "fall_damage", "true")], said
    now = asks(a)
    assert {name: v for name, v in now.items() if every[name] != v} == {"minecraft:keep_inventory": "true", "minecraft:respawn_radius": "7"}, now
    assert reaches(a, "execute in minecraft:the_nether run gamerule respawn_radius", (b,)) == [tr("commands.gamerule.query", "respawn_radius", "7")]


@test()
def rules_more_who_is_on_its_way_is_told_when_it_arrives(srv: Server):
    """A rule a client is told of (immediate_respawn, reduced_debug_info), set while a player is between two dimensions - it has left the
    one, and the portal on the other side is looked for yet: it is told as it arrives, and has what everybody has."""
    a, b = _more_start(srv)
    types(a, "tp @s 44.5 -60 34.5", b)
    types(a, "fill 40 -61 40 43 -57 40 minecraft:obsidian", b)
    types(a, "fill 41 -60 40 42 -58 40 minecraft:air", b)
    types(a, "setblock 41 -60 40 minecraft:fire", b)
    types(a, "tp Bob 42.0 -60 44.5", b)
    for n in range(8):
        value = ("true", "false")[n % 2]
        before, mark, events = len(b.respawns), len(b.entity_log), []
        a.send("chat_command", mc.mc_str("tp Bob 42.0 -60 40.5"))
        hears_until(lambda: b.entity_id not in a.entities, a, ticks=400, what="Bob gone from the overworld")
        a.send("chat_command", mc.mc_str(f"gamerule immediate_respawn {value}"))
        a.send("chat_command", mc.mc_str(f"gamerule reduced_debug_info {value}"))
        for _ in range(400):
            hears(1, a)
            hears(1, b, events=events)
            if len(b.respawns) > before and (13, 0.0) in events:
                break
        for _ in range(6):
            hears(1, a)
            hears(1, b, events=events)
        told = [what for name, eid, what in b.entity_log[mark:] if name == "entity_event" and eid == b.entity_id and what in (22, 23)]
        assert b.respawns[-1]["dimension"] == "minecraft:the_nether", (n, b.respawns)
        assert [v for e, v in events if e == 11][-1:] == [1.0 if value == "true" else 0.0], (n, events)
        assert told[-1:] == [22 if value == "true" else 23], (n, told)
        b.send("player_loaded")
        a.mark_chat_read()
        a.send("chat_command", mc.mc_str("execute in minecraft:overworld run tp Bob 42.0 -60 44.5"))
        hears_until(lambda: b.respawns[-1]["dimension"] == "minecraft:overworld", b, a, ticks=400, what="Bob back")
        b.send("player_loaded")
        hears(16, a, b)
        a.mark_chat_read()


@test()
def rules_more_the_way_home_from_the_end_asks_where_home_is(srv: Server):
    """allow_entering_nether_using_portals off, and the end's portal, which leads a player to its own place (EndPortalBlock: the place is
    looked for, and then the rule is asked of the level it is in): one whose place in the nether is none any more goes to the world's
    spawn, and is told so; one whose place there is good stays in the end. On again, it goes there."""
    a, b = _more_start(srv)

    def to_the_end() -> None:
        a.send("chat_command", mc.mc_str("execute in minecraft:the_end run tp Bob 100.5 49 0.5"))
        hears_until(lambda: b.respawns and b.respawns[-1]["dimension"] == "minecraft:the_end", b, a, ticks=400, what="Bob in the end")
        b.send("player_loaded")
        hears(16, a, b)
        a.mark_chat_read()

    def steps_in(ticks: int = 60) -> tuple:
        """What it was told of levels and events since, and where it is."""
        before, events = len(b.respawns), []
        a.send("chat_command", mc.mc_str("execute in minecraft:the_end run tp Bob 100.5 49 2.5"))
        for _ in range(ticks):
            hears(1, a)
            hears(1, b, events=events)
        a.mark_chat_read()
        return [r["dimension"] for r in b.respawns[before:]], events, tuple(b.teleported[:3])
    _more_in_the_nether(a, b, "8.5 70 4.5")
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run setblock 8 70 8 minecraft:stone"))
    hears(10, a, b)
    to_the_end()
    a.send("chat_command", mc.mc_str("execute in minecraft:the_end run setblock 100 49 2 minecraft:end_portal"))
    hears(10, a, b)
    went, events, _ = steps_in()                # (the first time there are the credits)
    assert went == [] and (4, 0.0) in events, (went, events)
    b.send("client_command", varint(0))
    hears_until(lambda: b.respawns[-1]["dimension"] == "minecraft:overworld", b, a, ticks=400, what="Bob back from the credits")
    b.send("player_loaded")
    hears(6, a, b)
    a.mark_chat_read()
    _more_rule(a, "allow_entering_nether_using_portals", "false", b)

    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run spawnpoint Bob 8 70 8"))
    hears(10, a, b)
    to_the_end()
    went, events, at = steps_in()
    assert went[-1:] == ["minecraft:overworld"] and at == SPAWN and (0, 0.0) in events, (went, events, at)
    b.send("player_loaded")

    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run spawnpoint Bob 8 90 8"))
    hears(10, a, b)
    to_the_end()
    went, _, at = steps_in()
    assert "minecraft:the_nether" not in went and b.respawns[-1]["dimension"] == "minecraft:the_end", went
    assert abs(at[0] - 100.5) < 1 and abs(at[1] - 49.0) < 1 and abs(at[2] - 2.5) < 1, at
    b.send("player_loaded")
    a.send("chat_command", mc.mc_str("execute in minecraft:the_end run tp Bob 100.5 49 0.5"))
    hears(20, a, b)
    a.mark_chat_read()
    _more_rule(a, "allow_entering_nether_using_portals", "true", b)
    went, _, at = steps_in()
    assert went[-1:] == ["minecraft:the_nether"] and at[0] == at[2] == 8.5 and 90.0 <= at[1] < 90.2, (went, at)


@test()
def rules_more_who_watches_has_the_chunks_it_comes_into(srv: Server):
    """spectators_generate_chunks off: a spectator that left where nobody is has, as it comes back, the chunks about it that every join
    holds for a moment (PrepareSpawnTask: TicketType.PLAYER_SPAWN) - five by five of them -, and none where it goes from there."""
    a, b = _more_start(srv)
    types(a, "gamemode spectator Bob", b)
    _more_rule(a, "spectators_generate_chunks", "false", b)
    types(a, "tp Bob 1000.5 -60 1000.5", b)
    hears(10, a, b)
    b.close()
    srv.wait_log("Bob left the game")
    hears(4, a)
    b = srv.client()
    b.login("Bob", False)
    b.configure(view_distance=2)
    told = mc.parse_login(b.expect("login"))
    b.entity_id, b.dimension = told["entity_id"], told["dimension"]
    near = {(62 + dx, 62 + dz) for dx in range(-2, 3) for dz in range(-2, 3)}
    hears_until(lambda: near <= set(b.chunks), b, a, ticks=2000, what="the chunks about Bob")
    b.send("player_loaded")
    a.mark_chat_read()
    types(a, "tp Bob 3000.5 -60 1000.5", b)
    hears(60, a, b)
    assert b.chunk_center == (187, 62) and not b.chunks, sorted(b.chunks)


def _more_joined(srv: Server, name: str) -> bool:
    return re.search(rf"\b{name} \(\S+\) joined \[", srv.read_log()) is not None


def _more_seated(srv: Server) -> int:
    """How many have a seat (the server list's number): who waits for a place has one from when its game has it."""
    c = srv.client()
    c.handshake(1)
    c.send("status_request")
    n = json.loads(c.expect("status_response").str())["players"]["online"]
    c.close()
    return n


def _more_held_up(srv: Server) -> tuple:
    """A world of terrain with one worker that makes it, which has Alice's view to make, far from everything: whoever comes for the first
    time waits for the chunk of the world's spawn, which is on the other side. (The other worker reads files, so that they come as far
    as that.) Alice, how somebody comes, and how the worker is let go."""
    a = srv.client()
    home = join(a, "Alice")["teleport"]["pos"]
    a.send("player_loaded")
    hears(4, a)             # (whatever comes between: in a world that is new water begins to run, and so on)
    srv.console("op Alice")
    hears_until(lambda: a.permission_level == 4, a, what="an operator")
    a.mark_chat_read()

    def looks_so_far(chunks: int) -> None:
        a.send("client_information", mc.mc_str("en_us") + struct.pack(">b", chunks) + varint(0) + b"\x01\x7f" + varint(1) + b"\x00\x01" + varint(0))
    types(a, "setworldspawn -20000 100 -20000")
    looks_so_far(16)
    types(a, "tp @s 20000 200 20000")

    def comes(name: str, seats: int) -> Client:
        """`seats`: how many are taken once its game has it."""
        c = srv.client(timeout=120.0)
        c.login(name, False)
        c.configure(view_distance=2)
        hears_until(lambda: _more_seated(srv) == seats, a, ticks=2000, what=f"a seat for {name}")
        hears(10, a)
        assert not _more_joined(srv, name), f"{name} was held up by nothing"
        return c

    def free() -> None:
        looks_so_far(2)
        types(a, "tp @s {} {} {}".format(*home))
    return a, comes, free


def _more_put_out(c: Client) -> dict:
    """The first a client is told in the game is why it is not to be there."""
    name, r = c.recv()
    assert name == "disconnect", name
    why = r.nbt()
    return why if isinstance(why, dict) else {"text": why}


def _more_of_nobody(srv: Server, a: Client, *names: str) -> None:
    """Nobody has heard of them, and nothing is kept of them."""
    lines = [json.dumps(m[1]) for m in a.chat if m[0] == "system"]
    log = srv.read_log()
    for name in names:
        assert not [line for line in lines if "multiplayer.player." in line and name in line], (name, lines)
        assert not _more_joined(srv, name) and f"{name} left" not in log, name
        kept = [f for _, _, files in os.walk(srv.world) for f in files if mc.offline_uuid(name) in f.replace("-", "")]
        assert kept == [], (name, kept)


@test(heavy=True, level_type="minecraft:normal", level_seed=20261123, generate_structures="false", generate_nether_and_end="false",
      worker_threads=2, max_players=3, view_distance=16)
def rules_more_who_waits_for_a_place_is_nobody(srv: Server):
    """Somebody who has never been here waits for the chunks it may appear in, and is nobody's player until then (PrepareSpawnTask): no
    line of an operator's finds it; when its connection closes, its seat - the last there is - is the next one's at once; when its
    profile logs in once more, or is banned, it is told that and nothing else, and the other has its turn. Nobody hears of any of
    them, and nothing is kept. Once the chunks can be made, who still waits comes in."""
    a, comes, free = _more_held_up(srv)
    c, f = comes("Carol", 2), comes("Frank", 3)
    assert types(a, "kick Carol") == [failure(tr("argument.entity.notfound.player"))]
    try:
        srv.client().login("Grace", False)
        raise AssertionError("there was a seat for Grace")
    except ConnectionRefusedError as e:
        assert "multiplayer.disconnect.server_full" in str(e), e
    c.close()
    hears_until(lambda: _more_seated(srv) == 2, a, ticks=2000, what="Carol's seat free")
    first = comes("Dave", 3)
    assert types(a, "ban Frank")[0]["translate"] == "commands.ban.success"
    assert _more_put_out(f)["translate"].startswith("multiplayer.disconnect.banned")
    hears_until(lambda: _more_seated(srv) == 2, a, ticks=2000, what="Frank's seat free")
    second = srv.client(timeout=120.0)
    second.login("Dave", False)
    second.configure(view_distance=2)
    assert _more_put_out(first) == tr("multiplayer.disconnect.duplicate_login")
    hears_until(lambda: _more_seated(srv) == 2, a, ticks=2000, what="a seat for the other Dave")
    hears(10, a)
    assert types(a, "ban Dave")[0]["translate"] == "commands.ban.success"
    assert _more_put_out(second)["translate"].startswith("multiplayer.disconnect.banned")
    for gone in (f, first, second):
        gone.close()
    hears_until(lambda: _more_seated(srv) == 1, a, ticks=2000, what="Dave's seat free")
    last = comes("Erin", 2)
    _more_of_nobody(srv, a, "Carol", "Frank", "Dave", "Erin")
    free()
    hears_until(lambda: any("multiplayer.player.joined" in line and "Erin" in line for line in map(json.dumps, (m[1] for m in a.chat))), a,
                what="Erin in the world")
    assert mc.parse_login(last.expect("login"))["dimension"] == "minecraft:overworld"
    _more_of_nobody(srv, a, "Carol", "Frank", "Dave")


@test(heavy=True, level_type="minecraft:normal", level_seed=20261123, generate_structures="false", generate_nether_and_end="false",
      worker_threads=2, view_distance=16)
def rules_more_who_waits_for_a_place_is_put_out_by_a_stop(srv: Server):
    """The server stops while somebody waits for a place: it is told so, as anybody, and nothing is kept of it."""
    a, comes, _ = _more_held_up(srv)
    c = comes("Carol", 2)
    srv.console("stop")
    assert _more_put_out(c) == tr("multiplayer.disconnect.server_shutdown")
    srv.proc.wait(timeout=30)
    _more_of_nobody(srv, a, "Carol")
    assert srv.stop() == 0
