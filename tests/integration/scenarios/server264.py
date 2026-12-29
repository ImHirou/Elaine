# SPDX-License-Identifier: GPL-3.0-or-later
# What 26.4 changed of the server's own classes (server.level, server.players, network.chat) and a client can see: the block that a
# player is done with too early, the dust of one that should have broken, where whoever only looks on appears. Run in the names of run.py.


@test(gamemode="survival")
def a_block_done_too_early_breaks_in_its_time(srv: Server):
    """ServerPlayerGameMode.tick: a client that says it is done before it can be (under seven tenths) has the block counted on for
    it, by the ticks since it was begun ("gameTicks - delayedTickStart"): of dirt, a fifteenth a tick by hand, it is gone some
    fifteen ticks after the first packet - and not at once, however long the player has been here."""
    a, b, _, _ = hurt_start(srv)
    a.send("move_player_status_only", b"\x01")      # (on the ground: in the air a block takes five times as long)
    pos = (int(SPAWN[0]) + 1, -61, int(SPAWN[2]) + 1)
    run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} dirt")
    collect(a, 40)              # (sixty ticks and more of a player's: a fifteenth of each of them is four blocks of dirt)
    before = len(a.level_events)
    dig(a, pos, 1)
    assert collect(a, 3) == {}
    dig(a, pos, 2, STOP_DESTROY)
    went = 3
    while pos not in (got := collect(a, 1)):
        went += 1
        assert went < 30, "it never broke"
    assert got[pos] == AIR and 12 <= went <= 16, (got, went)
    # Nothing is said of dust while it is counted on: that is of a block somebody is at.
    assert len([e for e in a.level_events[before:] if e[0] in MINING_EVENTS]) <= 4, a.level_events[before:]


@test(gamemode="survival")
def a_block_that_should_be_gone_makes_no_dust(srv: Server):
    """...and one that a client goes on with past its time - it never says that it is done - is cracked to the end and no more
    is heard of it: the level events 2019 and 2020 are of a progress from nought to one."""
    a, b, _, _ = hurt_start(srv)
    a.send("move_player_status_only", b"\x01")      # (on the ground: in the air a block takes five times as long)
    pos = (int(SPAWN[0]) + 1, -61, int(SPAWN[2]) + 1)
    run_command(a, f"setblock {pos[0]} {pos[1]} {pos[2]} dirt")
    collect(b)
    before = len(b.level_events)
    dig(a, pos, 1)
    assert collect(a, 30) == {}         # (it is the client that breaks it)
    collect(b)
    events = [e for e in b.level_events[before:] if e[0] in MINING_EVENTS]
    assert [e[0] for e in events] == [2020 if spent % 4 == 0 else 2019 for spent in range(1, 15)], events
    assert {e[1] for e in events} == {pos}, events


@test()
def who_looks_on_appears_where_the_world_begins(srv: Server):
    """PlayerSpawnFinder.findSpawn: where the world's own game mode is spectator nobody looks for ground or for room - who comes for
    the first time is at the bottom of the block the world begins at, in the middle of a stone as well as in the air."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")

    def appears(name: str) -> tuple:
        c = srv.client()
        pos = join(c, name)["teleport"]["pos"]
        c.close()
        srv.wait_log(f"{name} left the game")
        run_command(a, "list")          # (she is told of both)
        return pos

    run_command(a, "setworldspawn 20 -60 4")
    run_command(a, "setblock 20 -60 4 stone")
    assert appears("Guest0") == (20.5, -59.0, 4.5)
    run_command(a, "defaultgamemode spectator")
    assert appears("Guest1") == (20.5, -60.0, 4.5)
    run_command(a, "setworldspawn 20 -40 4")
    assert appears("Guest2") == (20.5, -40.0, 4.5)
    run_command(a, "defaultgamemode creative")
    assert appears("Guest3") == (20.5, -59.0, 4.5)


@test()
def a_move_is_told_in_the_tick_it_is_made(srv: Server):
    """ServerLevel.tick, "entityTracking" behind the entities' ticks: what they did is told in that tick, where 26.3 told it with the
    next. A command is read as a tick begins, and all that the tick before it told is here by its answer: so when that told of a move
    - every third time, of a pig -, the pig is where it was told to be, to the last step."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    run_command(a, f"summon pig {SPAWN[0]} {SPAWN[1] + 2} {SPAWN[2] + 3} {{{NO_SPEED},NoGravity:1b,Motion:[0.5d,0.0d,0.0d]}}", ticks=1)
    pig, told = None, []
    for _ in range(18):
        was = pig and pig.pos
        said = run_command(a, "data get entity @e[type=pig,limit=1] Pos", ticks=1)["said"]
        (pig,) = of_type(a, "kPig").values()
        if was and pig.pos != was:
            at = tag_numbers(shown(said[0]["with"][-1]))
            told.append(max(abs(p - q) for p, q in zip(at, pig.pos)))
    assert len(told) >= 4 and max(told) < 1 / 2048, told
