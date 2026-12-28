# SPDX-License-Identifier: GPL-3.0-or-later
# The bat (src/server/mobs/mob_bat.cpp).

BAT_FLAGS = mc._constants("entities.hpp", "bat")["kIdFlags"]
BAT_LIFTOFF = 1025      # LevelEvent.SOUND_BAT_LIFTOFF


def _bat_hangs(e) -> bool:
    return bool(e.data.get(BAT_FLAGS, (0, 0))[1] & 1)


def _bat_up(a: Client, x: float, more: str = "", roof: str = "stone") -> tuple:
    """A bat that hangs under a block, three over the ground, and the block it is in."""
    y, z = SPAWN[1] + 2, SPAWN[2]
    at = (math.floor(x), math.floor(y), math.floor(z))
    run_command(a, f"setblock {at[0]} {at[1] + 1} {at[2]} {roof}")
    e = _mob(a, "kBat", f"summon bat {at[0] + 0.5} {y} {at[2] + 0.5} {{BatFlags:1b{more}}}")
    assert _bat_hangs(e), e.data
    return e, at


def _bat_lets_go(a: Client, e, at: tuple, why: str, told: bool = True) -> None:
    """It does with the next tick - heard as it takes off, unless it was hurt or is silent."""
    mark = len(a.level_events)
    step_game(a, 1)
    assert not _bat_hangs(e), why
    assert [v[:2] for v in a.level_events[mark:]] == ([(BAT_LIFTOFF, at)] if told else []), (why, a.level_events[mark:])


@test()
def bat_hangs_until_somebody_comes(srv: Server):
    """Bat.customServerAiStep, of one that hangs: it stays for as long as the block over it does and nobody is within four blocks. It
    is right under that block, and does not move. A silent one lets go unheard."""
    a = wet_start(srv)
    x, y, z = SPAWN
    e, at = _bat_up(a, x + 7)
    silent, _ = _bat_up(a, x + 7 + 5, ",Silent:1b")
    step_game(a, 60)
    assert _bat_hangs(e) and _bat_hangs(silent)
    assert near(e.pos, (at[0] + 0.5, at[1] + 1 - 0.9, at[2] + 0.5)), e.pos     # ("floor(getY()) + 1.0 - getBbHeight()")
    # Alice, who is given everything - she is somebody all the same -, two blocks and a half beside it.
    run_command(a, f"tp Alice {x + 5} {y} {z}")
    _bat_lets_go(a, e, at, "somebody comes")
    step_game(a, 30)
    assert math.dist(e.pos, (at[0] + 0.5, at[1] + 0.1, at[2] + 0.5)) > 0.5, "it flies away"
    assert _bat_hangs(silent), "it is far enough off"
    run_command(a, f"tp Alice {x + 10} {y} {z}")
    _bat_lets_go(a, silent, at, "somebody comes to the silent one", told=False)


@test()
def bat_lets_go_of_what_is_no_whole_block(srv: Server):
    """...and it lets go as the block goes, under glass, which is no conductor, and as it is hurt - by what hurts it: one that nothing
    hurts hangs on."""
    a = wet_start(srv)
    x = SPAWN[0]
    e, at = _bat_up(a, x + 7)
    step_game(a, 5)
    run_command(a, f"setblock {at[0]} {at[1] + 1} {at[2]} air")
    _bat_lets_go(a, e, at, "its block is gone")
    run_command(a, "kill @e[type=bat]")
    e, at = _bat_up(a, x + 10, roof="glass")
    _bat_lets_go(a, e, at, "it hangs from glass")
    run_command(a, "kill @e[type=bat]")
    e, at = _bat_up(a, x + 13, ",Tags:[hit]")
    safe, _ = _bat_up(a, x + 17, ",Invulnerable:1b,Tags:[safe]")
    step_game(a, 2)
    mark = len(a.level_events)
    assert said_one(a, "damage @e[tag=hit,limit=1] 1")["translate"] == "commands.damage.success"
    settle(a)
    assert not _bat_hangs(e) and a.level_events[mark:] == [], a.level_events[mark:]
    assert said_one(a, "damage @e[tag=safe,limit=1] 1") == failure(tr("commands.damage.invulnerable"))
    step_game(a, 2)
    assert _bat_hangs(safe)


@test()
def bat_flies_about(srv: Server):
    """One that flies goes where it draws, a few blocks at a time, and is not hurt by coming down - though all it ever went down counts as a fall, which no ground ends (Entity.updateFallDistanceAndCheckFallDamage, Bat.checkFallDamage). (Of one that /summon makes a tag says nothing, so it does not hang: Bat.readAdditionalSaveData.)"""
    a = wet_start(srv)
    x, y, z = SPAWN
    e = _mob(a, "kBat", f"summon bat {x + 6} {y + 6} {z}")
    assert not _bat_hangs(e) and _entity_tag(a, "@e[type=bat,limit=1]", "BatFlags") == "0b"
    places = []
    for _ in range(40):
        step_game(a, 5)
        places.append(e.pos)
    assert len({tuple(round(v, 1) for v in p) for p in places}) > 30, places
    assert all(math.dist(p, q) < 5 * 1.2 for p, q in zip(places, places[1:])), places
    assert _entity_tag(a, "@e[type=bat,limit=1]", "Health") == "6.0f"
    fell = sum(max(0.0, p[1] - q[1]) for p, q in zip(places, places[1:]))
    assert float(_entity_tag(a, "@e[type=bat,limit=1]", "fall_distance").rstrip("d")) >= fell > 0.0, places


@test(spawn_mobs="true")
def bat_comes_by_itself_in_the_dark(srv: Server):
    """Bat.checkBatSpawnRules: on stone, under the top of its column, where it is darker than a draw of four - in a room of stone with no
    light in it, and not in the same room with a ceiling that shines. (No monster comes: the rule spawn_monsters.)"""
    a = srv.client()
    join(a, "Alice", view=10)
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    assert run_command(a, "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
    run_command(a, "tick rate 1000")
    run_command(a, "gamerule spawn_monsters false")
    # A chunk of its own, over 24 blocks from her: "level.getNearestPlayer(..)", 24.0 * 24.0.
    run_command(a, "fill 48 -61 0 63 -56 15 stone hollow")
    run_command(a, "fill 49 -57 1 62 -57 14 glowstone")
    run_command(a, "kill @e[type=!player]")
    step_game(a, 300)
    assert not of_type(a, "kBat"), "in the light"
    run_command(a, "fill 49 -57 1 62 -57 14 air")
    assert _until(a, lambda: of_type(a, "kBat"), 300), "nor in the dark"
    for e in of_type(a, "kBat").values():
        px, py, pz = e.spawned[0]
        assert 49 <= px <= 63 and -60 <= py < -56 and 1 <= pz <= 15, e.spawned
