# SPDX-License-Identifier: GPL-3.0-or-later
# The giant (net.minecraft.world.entity.monster.Giant): a monster with no goals.


@test()
def test_giant_stands_where_it_is_put(srv: Server):
    """A giant is a Monster whose class adds no goal: an operator is told so - an empty list, where a body without a mind has none to
    tell -, and it is after nobody, whoever stands before it or hits it. Peace takes it, as it does every monster."""
    a = monster_start(srv)
    x, y, z = SPAWN
    change_mode(a, "gamemode survival")
    giant = _mob(a, "kGiant", f"summon giant {x + 5} {y} {z} {{OnGround:1b}}")
    one = "@e[type=giant,limit=1]"
    step_game(a, 100)
    told = [a.debug_values.get((giant.id, mc.DEBUG_SUBSCRIPTION[key])) for key in ("kGoalSelectors", "kEntityPaths")]
    assert told == [[], None], told
    assert giant.pos == (x + 5, y, z) and _entity_tag(a, one, "Health") == "100.0f", giant.pos
    assert run_command(a, f"damage {one} 5 minecraft:player_attack by @s")["said"][0]["translate"] == "commands.damage.success"
    step_game(a, 60)
    assert _entity_tag(a, one, "Health") == "95.0f" and a.health == 20.0, a.health
    # (The blow threw it back, and that is all it goes.)
    assert _flat_distance(giant, x + 5, z) < 1.5 and giant.pos[1] == y, giant.pos
    run_command(a, "difficulty peaceful")
    assert _until(a, lambda: not of_type(a, "kGiant"), 3) is not None
