# SPDX-License-Identifier: GPL-3.0-or-later
# What 26.4 made of commands: what an argument looks up as it is read, what of loot is held against its context, `^ ^` over the
# ground, times that are doubles, effects by a tag of them. The words were read from the jar's classes; against the vanilla server:
# compare.py records_probe -k commands264.

def _c264_op(srv: Server) -> Client:
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    make_op(srv, a, "Alice")
    return a


NOT_VALID = failure(tr("argument.resource.validation_failed"))


@test()
def commands264_loot_is_held_against_its_context(srv: Server):
    """A table, a modifier, a number, a slot source that asks for what the line has not to give is refused as it is read, with no place
    shown and the reason in the log; where the context has it, or what asks is never done, the line is run. A condition is never wrong."""
    a = _c264_op(srv)
    since = len(srv.read_log())
    assert said_one(a, "loot give @s loot minecraft:blocks/coal_ore") == NOT_VALID      # (how much coal asks for the tool's fortune)
    srv.wait_log("{minecraft:blocks/coal_ore@minecraft:loot_table}.pools[0].entries[0].children[1].modifier.functions[0]: "
                 "Parameters [<parameter minecraft:tool>] are not provided in this context", since=since)
    assert said_one(a, "loot give @s fish minecraft:blocks/coal_ore ~ ~ ~")["translate"] == "commands.drop.success.single"
    assert said_one(a, "loot give @s loot minecraft:blocks/stone")["translate"] == "commands.drop.success.single"
    takes = "{type:copy_name,source:attacker%s}"
    run_command(a, "item replace entity @s weapon with stone")
    assert said_one(a, "item modify entity @s weapon " + takes % "") == NOT_VALID
    assert said_one(a, "item modify entity @s weapon " + takes % ",condition:{type:killed_by_player}")["translate"] == \
        "commands.item.entity.modify.success.single"
    level = "{type:enchantment_level,amount:1}"
    assert said_one(a, "compute default float " + level) == NOT_VALID
    chosen = "{type:conditional,condition:{type:killed_by_player},on_true:%s,on_false:2}" % level
    assert said_one(a, "compute default float " + chosen) == tr("commands.compute.result.unnamed.exact", 2)
    assert said_one(a, "execute if predicate {type:killed_by_player}") == failure(tr("commands.execute.conditional.fail"))
    # Of somebody a line is about there is a target, and else there is none.
    whose = "{type:score,target:{type:context,target:target_entity},score:none,fallback:4}"
    assert said_one(a, "compute entity @s integer " + whose) == tr("commands.compute.result.unnamed.exact", 4)
    assert said_one(a, "compute default integer " + whose) == NOT_VALID
    # While somebody types it is nobody's to say (SuggestionContext: LAZY): what may stand behind it is offered.
    assert said_one(a, "loot give @s fish minecraft:entities/zombie ~ ~ ~ mainhand") == NOT_VALID
    assert suggestions(a, "/loot give @s fish minecraft:entities/zombie ~ ~ ~ main")[2] == ["mainhand"]


@test()
def commands264_functions_are_held_to_what_there_is():
    """A function with a line that names an advancement or a recipe there is not, or loot that asks for what it cannot have, is not there; one that
    names those of its own pack is. Of a macro that is found out when it is filled in: behind all its lines, and with a word of its own."""
    with _PacksWorld() as w:
        _packs_write(w.path, "p", {
            "e/advancement/mine.json": json.dumps({"criteria": {"a": {"trigger": "minecraft:impossible"}}}),
            "e/function/own.mcfunction": ["advancement grant @s only e:mine"],
            "e/function/none.mcfunction": ["advancement grant @s only e:none"],
            "e/function/recipe.mcfunction": ["recipe give @s e:none"],
            "e/function/loot.mcfunction": ["say here", "loot give @s loot minecraft:blocks/coal_ore"],
            "e/function/fills.mcfunction": ["$loot give @s loot minecraft:blocks/$(what)"],
            "e/function/long.mcfunction": ["$say " + "$(a)" * 70],
            "e/function/both.mcfunction": ["$loot give @s loot minecraft:blocks/$(what)", "$nonsense $(what)"]})
        srv = w.start()
        a = _packs_op(srv)
        log = srv.read_log()
        assert suggestions(a, "/function e:")[2] == ["e:both", "e:fills", "e:long", "e:own"], log
        assert "Failed to load function e:none" in log and "Failed to load function e:recipe" in log and "Failed to load function e:loot" in log, log
        run_command(a, "function e:own")        # (its lines say nothing)
        assert said_one(a, "execute if entity @s[advancements={e:mine=true}]").get("translate") == "commands.execute.conditional.pass_count"
        assert "instantiationFailure" not in str(run_command(a, "function e:fills {what:'stone'}")["said"])
        wrong = str(run_command(a, "function e:fills {what:'coal_ore'}")["said"])
        lacks = " at {minecraft:blocks/coal_ore@minecraft:loot_table}.pools[0].entries[0].children[1].modifier.functions[0]: " \
                "Parameters [<parameter minecraft:tool>] are not provided in this context"
        assert "commands.function.error.validation" in wrong and "Failed to validate function 'e:fills': " + lacks in wrong, wrong
        wrong = str(run_command(a, "function e:both {what:'coal_ore'}")["said"])
        assert "commands.function.error.parse" in wrong and "commands.function.error.validation" not in wrong, wrong
        # One that grows over two million letters is such an error as well, and no more the end of all that runs (26.3: "command.failed").
        words = run_command(a, "function e:long {a:%s}" % ("x" * 30_000))["said"]
        assert words[-1] == failure(tr("commands.function.instantiationFailure", "e:long", tr("commands.function.error.validation", "e:long",
                                       "Command too long: 2010004 characters, contents: say " + "x" * 508 + "..."))), str(words)[:600]
        # `debug function` asks for the level once more than `debug` does, and is told so: a client asks before it runs one by a click.
        debug = a.commands["children"]["debug"]
        assert debug["restricted"] and debug["children"]["function"]["restricted"] and not debug["children"]["start"]["restricted"], debug


@test()
def commands264_effects_by_a_tag():
    """/effect takes a tag of effects: what is told is how many came, or went, and whom to - one by name, more by their number; where none did it
    is an error that says of how many it was asked. A tag of none is one, and so is what does not live."""
    with _PacksWorld() as w:
        _packs_write(w.path, "p", {"e/tags/mob_effect/two.json": ["speed", "minecraft:haste"], "e/tags/mob_effect/no.json": []})
        srv = w.start()
        a = _packs_op(srv)
        E, alice = mc.EFFECT, player_name("Alice")
        give = lambda whom, what: said_one(a, f"effect give {whom} {what}")
        assert give("@s", "#e:two") == tr("commands.effect.give.success.single", 2, alice)
        assert set(a.effects[a.entity_id]) == {E["kSpeed"], E["kHaste"]}, a.effects
        assert give("@s", "#e:two 5") == failure(tr("commands.effect.give.failed.single", 2, alice))      # (what she has outlasts them)
        assert said_one(a, "effect clear @s speed") == tr("commands.effect.clear.specific.success.single", 1, alice)
        assert said_one(a, "effect clear @s #e:two") == tr("commands.effect.clear.specific.success.single", 1, alice)
        assert said_one(a, "effect clear @s #e:two") == failure(tr("commands.effect.clear.specific.failed.single", alice))
        x, y, z = (int(v) for v in SPAWN)
        for i in range(2):
            run_command(a, f"summon pig {x + 2 + i} {y} {z} {{{NO_SPEED}}}")
        run_command(a, f"summon marker {x} {y} {z}")
        assert give("@e[type=pig]", "#e:two") == tr("commands.effect.give.success.multiple", 4, 2)
        assert give("@e[type=!player]", "#e:two 5") == failure(tr("commands.effect.give.failed.multiple", 2, 3))   # (the marker is one of those asked)
        assert said_one(a, "effect clear @e[type=!player] speed") == tr("commands.effect.clear.specific.success.multiple", 2, 2)
        assert said_one(a, "effect clear @e[type=!player] speed") == failure(tr("commands.effect.clear.specific.failed.multiple", 3))
        assert give("@s", "#e:no") == said_one(a, "effect clear @s #e:no") == failure(tr("commands.effect.no_effects"))
        assert not_there(a, "effect give @s #e:none", "e:none", "minecraft:mob_effect", tag=True)
        # `store result` has how many effects it was.
        run_command(a, "scoreboard objectives add n dummy")
        run_command(a, "execute store result score @s n run effect give @s #e:two")
        assert said_one(a, "scoreboard players get @s n")["with"][1] == 2


@test()
def commands264_two_of_them_go_over_the_ground(srv: Server):
    """`^ ^`: to the left and ahead of where the source is turned, however high it looks - both of them or none. And a time is a double, whose end
    is an int's."""
    a = _c264_op(srv)
    run_command(a, "tp @s 8.5 -60 8.5 0 -90")       # (south, and looking straight up)
    assert said_one(a, "forceload add ^ ^32") == tr("commands.forceload.added.single", "[0, 2]", "minecraft:overworld")
    assert said_one(a, "forceload add ^-32 ^") == tr("commands.forceload.added.single", "[-2, 0]", "minecraft:overworld")
    assert said_one(a, "forceload query ^ ^32")["translate"] == "commands.forceload.query.success"
    line = "forceload query ^ 32"
    assert run_command(a, line)["said"] == [failure(tr("argument.pos.mixed")), here(line, 16)]
    run_command(a, "forceload remove all")
    line = "time add 100000d"           # (`time set` takes that for the name of a marker)
    got = run_command(a, line)["said"]
    assert got == [failure(tr("argument.time.tick_count_too_high", 2147483647, 2400000000)), here(line, 16)], got
    assert 16777217 in said_one(a, "time set 16777217")["with"]         # (no float has it)


@test()
def commands264_a_turned_mob_stays_so_for_a_tick(srv: Server):
    """What a command makes a mob look at, or turns it to, its own look leaves alone in the tick that comes (Mob.disableLookControlThisTick) - and
    takes back in the one behind: a pig that looks at nothing looks level."""
    a = _c264_op(srv)
    x, y, z = (int(v) for v in SPAWN)
    run_command(a, f"summon pig {x + 2} {y} {z} {{{NO_SPEED}}}")
    bowed = lambda: said_one(a, "execute if entity @e[type=pig,x_rotation=44..46]", ticks=1).get("translate") == "commands.execute.conditional.pass_count"
    run_command(a, "tick freeze")
    run_command(a, "rotate @e[type=pig,limit=1] 90 45")
    assert bowed()
    step_game(a, 1)
    assert bowed()
    step_game(a, 1)
    assert not bowed()
    # One that has no thought forgets it with that tick too (the end of Mob.tick): it is not kept for when it thinks again.
    run_command(a, "data merge entity @e[type=pig,limit=1] {NoAI:1b}")
    run_command(a, "rotate @e[type=pig,limit=1] 90 45")
    step_game(a, 1)
    assert bowed()
    run_command(a, "data merge entity @e[type=pig,limit=1] {NoAI:0b}")
    step_game(a, 1)
    assert not bowed()
