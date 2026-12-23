# SPDX-License-Identifier: GPL-3.0-or-later
# The vex (src/server/mobs/mob_vex.cpp).

VEX_FLAGS = mc._constants("entities.hpp", "vex")["kFlags"]


def _vex_charges(e) -> bool:
    return bool(e.data.get(VEX_FLAGS, (0, 0))[1] & 1)


@test()
def test_vex_comes_through_a_wall_and_hits(srv: Server):
    """Vex.VexChargeAttackGoal, through what is in its way: a survivor in a cell of stone is hit for nine - four of its own and the
    five of the sword it was made with. It is seen and heard to charge, and falls no more from its first tick on."""
    a = monster_start(srv)
    x, y, z = SPAWN
    bx, by, bz = (math.floor(v) for v in SPAWN)
    run_command(a, f"fill {bx - 1} {by} {bz - 1} {bx + 1} {by + 2} {bz + 1} stone")
    run_command(a, f"fill {bx} {by} {bz} {bx} {by + 1} {bz} air")
    vex = _mob(a, "kVex", f"summon vex {x + 6} {y + 2} {z}")
    assert vex.equipment[MAINHAND][:2] == (I["kIronSword"], 1), vex.equipment
    assert _entity_tag(a, "@e[type=vex,limit=1]", "drop_chances").replace(" ", "") == "{mainhand:0.0f}"
    change_mode(a, "gamemode survival")
    # (Whom it does not see it forgets in sixty ticks - TargetGoal's mustSee -, and whether it goes for her before that it draws: one
    # after the other tries.)
    for _ in range(12):
        run_command(a, "kill @e[type=vex]")
        step_game(a, 22)
        vex = _mob(a, "kVex", f"summon vex {x + 6} {y + 2} {z} {{equipment:{{mainhand:{{id:iron_sword}}}},{_hurt_by('Alice')}}}")
        had, heard, charged = a.health, len(a.sounds), False
        for tick in range(70):
            step_game(a, 1)
            charged = charged or _vex_charges(vex)
            if a.health < had:
                break
        if a.health < had:
            break
    assert a.health == had - 9.0, (had, a.health, tick, charged, vex.pos)
    assert charged and mc.SOUND["kEntityVexCharge"] in [s[0] for s in a.sounds[heard:]]
    assert _entity_tag(a, "@e[type=vex,limit=1]", "NoGravity") == "1b"


@test()
def test_vex_keeps_to_the_block_it_was_called_to(srv: Server):
    """Vex.VexRandomMoveGoal, of one that is after nobody: it goes about, seven blocks to a side and five up or down at the most from
    `bound_pos` - whatever is there: this one is in the ground half of the time."""
    a = monster_start(srv)
    x, y, z = SPAWN
    bx, by, bz = math.floor(x) + 4, math.floor(y) + 1, math.floor(z)
    vex = _mob(a, "kVex", f"summon vex {x + 4} {y + 1} {z} {{bound_pos:[I;{bx},{by},{bz}]}}")
    places = []
    for _ in range(60):
        step_game(a, 5)
        places.append(vex.pos)
    # (It is drawn on past its place by what speed it has: a block or two.)
    assert all(abs(p[0] - bx - 0.5) < 10 and abs(p[1] - by - 0.5) < 8 and abs(p[2] - bz - 0.5) < 10 for p in places), places
    assert len({tuple(math.floor(v) for v in p) for p in places}) > 12, places


@test()
def test_vex_withers_when_its_time_is_up(srv: Server):
    """Vex.tick: one with a time to live (`life_ticks`) loses a point of health as that is over and another every second, nothing keeps
    that off it for long; one without lives on."""
    a = monster_start(srv)
    x, y, z = SPAWN
    short = _mob(a, "kVex", f"summon vex {x + 5} {y + 1} {z} {{NoAI:1b,Tags:[short],life_ticks:5}}")
    run_command(a, f"summon vex {x + 5} {y + 1} {z + 3} {{NoAI:1b,Tags:[long]}}")
    left = lambda tag: float(_entity_tag(a, f"@e[tag={tag},limit=1]", "Health").rstrip("f"))
    step_game(a, 4)
    assert left("short") == 14 and _entity_tag(a, "@e[tag=short,limit=1]", "life_ticks") == "1"
    step_game(a, 1)
    assert left("short") == 13 and _entity_tag(a, "@e[tag=short,limit=1]", "life_ticks") == "20"
    step_game(a, 19)
    assert left("short") == 13
    step_game(a, 1)
    assert left("short") == 12
    step_game(a, 20 * 11)
    assert left("short") == 1
    step_game(a, 20 + 22)       # (...and the twenty ticks it dies for)
    assert short.id not in a.entities and left("long") == 14


@test()
def test_vex_is_after_whom_its_owner_is_after(srv: Server):
    """Vex.VexCopyOwnerTargetGoal: a vex whose owner is a zombie goes for the cow that the zombie was hurt by, as no vex does by itself;
    one that is nobody's lets the cow be."""
    a = monster_start(srv)
    x, y, z = SPAWN
    cow = _mob(a, "kCow", f"summon cow {x + 9} {y} {z} {{NoAI:1b,Tags:[cow]}}")
    zombie = _mob(a, "kZombie", f"summon zombie {x + 4} {y} {z} {{{NO_SPEED},{_hurt_by(cow)}}}")
    ints = _entity_tag(a, "@e[type=zombie,limit=1]", "UUID").replace(" ", "")
    owned = _mob(a, "kVex", f"summon vex {x + 4} {y + 5} {z} {{owner:{ints}}}")
    wild = _mob(a, "kVex", f"summon vex {x + 4} {y + 5} {z + 2}")
    health = lambda: float(_entity_tag(a, "@e[tag=cow,limit=1]", "Health").rstrip("f"))
    charged = False
    for _ in range(300):
        step_game(a, 1)
        # (Who charges has a target: VexChargeAttackGoal.canUse. Which of its goals for one runs, no client is told.)
        assert "VexChargeAttackGoal" not in _running(a, wild), "it is after somebody"
        charged = charged or "VexChargeAttackGoal" in _running(a, owned)
        if health() < 10:
            break
    assert charged
    # (Four of its own: it has no sword, for a tag made it - and the zombie, which does not move, hits nobody five blocks off.)
    assert health() == 6.0 and zombie.id in a.entities, health()
