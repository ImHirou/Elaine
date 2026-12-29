# SPDX-License-Identifier: GPL-3.0-or-later
# How a line is carried out (docs/conventions/command-execution.md): in every dimension it reaches, at once and in order. Run in the
# names of run.py: `mc`, `Server`, the helpers and `@test` are those.

ENGINE_THERE = "execute in minecraft:the_nether run "


def _engine_start(srv: Server) -> tuple:
    """Alice, an operator, in the overworld, and Bob, one too, in the nether, each on a floor of their own."""
    a, b = srv.client(), srv.client()
    join(a, "Alice"), join(b, "Bob")
    a.expect("player_info_update")
    for c in (a, b):
        c.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    make_op(srv, b, "Bob")
    told_by(a, ticks=4)
    b.order = []
    b.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
    crossed(b)
    b.send("player_loaded")
    pass_ticks((a, b), lambda got: any(m.get("translate") == "chat.type.admin" for m in a.said(0)))
    for line in (ENGINE_THERE + "fill 0 69 0 15 69 15 stone", "gamerule minecraft:command_block_output false"):
        assert len(reaches(a, line, (b,))) == 1, line
    pass_ticks((a, b), lambda got: True), told_by(b, ticks=4)
    a.mark_chat_read(), b.mark_chat_read()
    return a, b


def _engine_at_once(c: Client, *lines: str, behind: tuple = ()) -> list:
    """What `c` is told of these lines before the answer to a ping that is written right behind them - which a server gives where it
    comes to it, in the middle of what it reads: so whatever is said of the lines by then was done when each of them was. (`behind`: more lines, of the
    same write.)"""
    mark = len(c.chat)
    typed = lambda these: [("chat_command", mc.mc_str(line)) for line in these]  # noqa: E731
    c.send_together(*typed(lines), ("ping_request", struct.pack(">q", 0xE2617E)), *typed(behind))
    while True:
        name, r = c.recv()
        if name == "keep_alive":
            c.send("keep_alive", r.take(8))
        elif name == "pong_response":
            assert r.i64() == 0xE2617E
            return c.said(mark)


@test()
def engine_a_line_is_done_everywhere_when_it_is_answered(srv: Server):
    """Vanilla has one thread: what a command does in another level is done when it returns, and the line behind it finds it so. Here each
    dimension has its own, and stands still for a line that reaches into it: the answer of each is there before the ping behind it is
    answered, every line finds what the one before it did, and what several dimensions did of one line is one sentence."""
    a, b = _engine_start(srv)
    bob = player_name("Bob")
    # ---- somebody who is elsewhere: done where they are, and said here
    got = _engine_at_once(a, "experience add Bob 5 levels", "experience query Bob levels", "experience add @a 2 levels",
                          "experience query Bob levels", "experience query @s levels")
    assert got == [tr("commands.experience.add.levels.success.single", 5, bob), tr("commands.experience.query.levels", bob, 5),
                   tr("commands.experience.add.levels.success.multiple", 2, 2), tr("commands.experience.query.levels", bob, 7),
                   tr("commands.experience.query.levels", player_name("Alice"), 2)], got
    # ---- somewhere else: each line on what the last one left
    chest = "8 70 12"
    got = _engine_at_once(a, ENGINE_THERE + f"setblock {chest} chest", ENGINE_THERE + f"item replace block {chest} container.0 with diamond 2",
                          ENGINE_THERE + f"data get block {chest} Items[0].count", ENGINE_THERE + f"setblock {chest} air",
                          ENGINE_THERE + f"data get block {chest} Items")
    assert [m.get("translate") for m in got[:4]] == ["commands.setblock.success", "commands.item.block.replace.success.known_item",
                                                     "commands.data.block.query", "commands.setblock.success"], got
    assert "2" in str(got[2]["with"][-1]), got[2]
    assert got[4:] == [failure(tr("commands.data.block.invalid"))], got
    # ---- who has only just come into a dimension that held nobody is found by the line behind the one that made it
    got = _engine_at_once(a, "execute in minecraft:the_end run summon armor_stand 0.5 70 0.5 {Tags:[\"made\"],NoGravity:1b}", "kill @e[tag=made]",
                          "kill @e[tag=made]")
    assert [m.get("translate") for m in got[:2]] == ["commands.summon.success", "commands.kill.success.single"], got
    assert got[2:] == [failure(tr("argument.entity.notfound.entity"))], got
    # ---- a stack out of one dimension into the hands of everybody
    got = _engine_at_once(a, ENGINE_THERE + f"setblock {chest} chest", ENGINE_THERE + f"item replace block {chest} container.3 with emerald 7",
                          ENGINE_THERE + f"item replace entity @a hotbar.4 from block {chest} container.3")
    assert got[2] == tr("commands.item.entity.replace.success.multiple", 2), got
    pass_ticks((a, b), lambda _: a.slots[40] == b.slots[40] == plain("kEmerald", 7))
    # ---- what is wrong with a line is said once, however many dimensions were to do their part of it
    got = _engine_at_once(a, "give @a diamond_sword 101")
    assert len(got) == 1 and got[0]["extra"][0]["translate"] == "commands.give.failed.toomanyitems", got


@test()
def engine_a_command_block_counts_what_it_did_elsewhere(srv: Server):
    """BaseCommandBlock.performCommand: its callback counts a success, in whichever level that was. So the conditional block of a chain
    runs behind a command that did something in the nether, in the tick that did it, and not behind one that did nothing there."""
    a, b = _engine_start(srv)
    for x, line, behind in ((4, ENGINE_THERE + "setblock 4 70 4 gold_block", 1), (7, ENGINE_THERE + "kill @e[type=pig,distance=..100]", 0),
                            (10, "experience add Bob 1 levels", 1)):
        for block in (f"{x} -60 12 command_block[facing=east]{{Command:\"{line}\"}}",
                      f"{x + 1} -60 12 chain_command_block[facing=east,conditional=true]{{auto:1b,Command:\"setblock {x} -58 12 stone\"}}"):
            assert [m.get("translate") for m in run_command(a, "setblock " + block)["said"]] == ["commands.setblock.success"], block
        blocks = run_command(a, f"setblock {x} -60 13 redstone_block", ticks=5)["blocks"]
        assert (blocks.get((x, -58, 12)) == mc.BLOCK["kStone"]) == bool(behind), (x, blocks)
        assert block_data(srv, (x, -60, 12), "SuccessCount") == str(behind), x
    pass_ticks((a, b), lambda _: b.xp and b.xp[2] == 1)


@test()
def engine_two_dimensions_that_want_each_other_go_on(srv: Server):
    """Two games that need each other at the same moment - twenty lines from either side in one write, and a command block on either side
    that reaches across every tick - take turns: everybody is answered, both dimensions tick on, and the server stops in the middle of
    it as any other."""
    a, b = _engine_start(srv)
    over = "execute in minecraft:overworld run "
    for c, (x, y), other in ((a, (6, -60), ENGINE_THERE), (b, (6, 70), over)):
        ground = -50 if other is over else 80
        for n, block in enumerate(("stone", "air")):
            run, mark = f"repeating_command_block{{auto:1b,Command:\"{other}setblock 3 {ground} 3 {block}\"}}", len(c.chat)
            c.send("chat_command", mc.mc_str(f"setblock {x} {y} {3 + n} {run}"))
            pass_ticks((a, b), lambda _: tr("commands.setblock.success", x, y, 3 + n) in c.said(mark))
    lines = {c: [other + f"setblock {n % 16} {ground} 9 {'glass' if n < 16 else 'dirt'}" for n in range(20)]
             for c, other, ground in ((a, ENGINE_THERE, 90), (b, over, -40))}
    for turn in range(6):
        marks = {c: len(c.chat) for c in (a, b)}
        for c in (a, b):
            block = ("glass", "dirt")[turn % 2]
            c.send_together(*(("chat_command", mc.mc_str(line.replace("glass", block).replace("dirt", block))) for line in lines[c][:16]))
        own = lambda c: [m for m in c.said(marks[c]) if m.get("translate") == "commands.setblock.success"]  # noqa: E731
        pass_ticks((a, b), lambda _: all(len(own(c)) == 16 for c in (a, b)))
    # Each still ticks at its own pace: a hundred round trips of either, and the command blocks go on.
    for c in (a, b):
        c.mark_chat_read()
        pass_ticks((c,), lambda _, left=[100]: left.__setitem__(0, left[0] - 1) or left[0] == 0)
    count = block_data(srv, (6, -60, 3), "SuccessCount")
    assert count == "1", count
    assert srv.stop() == 0


@test()
def engine_who_may_run_no_commands_holds_no_dimension_up(srv: Server):
    """`/msg` is anybody's, and a spectator may ask for any entity there is: neither has another dimension stand still. The words are there a
    loop later, the spectator goes there when it is known where that is, and who whispered is told so at once."""
    a, b = _engine_start(srv)
    c = srv.client()
    join(c, "Carol")
    c.send("player_loaded")
    hears(4, a, b, c)
    mark, at = len(c.chat), len(b.chat)
    for n in range(3):
        c.send("chat_command", mc.mc_str(f"msg Bob hello {n}"))
    c.send("chat_command", mc.mc_str("msg Nobody hello"))
    pass_ticks((a, b, c), lambda _: len(b.chat) >= at + 3 and len(c.chat) >= mark + 4)
    assert len(b.chat) == at + 3 and len(c.chat) == mark + 4, (b.chat[at:], c.chat[mark:])
    assert [entry[0] for entry in c.chat[mark:]].count("system") == 1, c.chat[mark:]      # (No player was found)
    for n in range(3):
        assert f"hello {n}" in str(b.chat[at + n]) and f"hello {n}" in str(c.chat[mark + n]), (b.chat[at:], c.chat[mark:])
    run_command(a, "gamemode spectator Carol")
    hears(3, a, b, c)
    c.order = []
    c.send("teleport_to_entity", bytes.fromhex(mc.offline_uuid("Bob")))
    got = crossed(c, said=False)
    assert got["teleport"]["pos"] == (8.5, 70.0, 8.5), got["teleport"]


@test()
def engine_somebody_goes_while_a_line_waits(srv: Server):
    """A game that waits for the floor does what the one that has it tells it, in the middle of what its players sent: somebody may be put
    out there and then, and whoever had the last row of the table has another. The line behind is run by who typed it, and nobody else."""
    a, b = _engine_start(srv)
    over = "execute in minecraft:overworld run "
    for turn in range(6):
        c = srv.client()
        join(c, f"Guest{turn}")
        c.send("player_loaded")
        hears(4, a, b, c)
        c.order = []
        srv.console(ENGINE_THERE + f"tp Guest{turn} 4.5 70 4.5")
        crossed(c, said=False)
        mark, heard = len(b.chat), len(a.chat)
        b.send_together(*(("chat_command", mc.mc_str(over + f"setblock {n} -58 {turn} stone")) for n in range(8)))
        for n in range(8):
            c.send("chat_command", mc.mc_str(f"me {n}"))
        srv.console(f"kick Guest{turn} go")
        b.send_together(*(("chat_command", mc.mc_str(over + f"setblock {n} -58 {turn} stone")) for n in range(8, 16)))
        pass_ticks((a, b), lambda _: len([m for m in b.said(mark) if m.get("translate") == "commands.setblock.success"]) == 16)
        _access_put_out(c)
        # (Each of the sixteen is said to the other operator under the name of who typed it.)
        pass_ticks((a, b), lambda _: len([m for m in a.said(heard) if m.get("translate") == "chat.type.admin"
                                          and m["with"][1].get("translate") == "commands.setblock.success"]) == 16)
        said = [m["with"][0] for m in a.said(heard) if m.get("translate") == "chat.type.admin"
                and m["with"][1].get("translate") == "commands.setblock.success"]
        assert said == [player_name("Bob")] * 16, said


@test()
def engine_a_server_that_stands_is_reached_as_well(srv: Server):
    """A game that is frozen is led loop by loop, and listens between two of them: what a line does over there is done when it is answered,
    and who is there sees it with the next loop."""
    a, b = _engine_start(srv)
    assert [m["translate"] for m in run_command(a, "tick freeze")["said"]] == ["commands.tick.status.frozen"]
    pass_ticks((a, b), lambda _: b.tick_frozen)
    for n, block in enumerate(("gold_block", "diamond_block", "air")):
        got = _engine_at_once(a, ENGINE_THERE + f"setblock 5 70 5 {block}", f"experience set Bob {n + 3} levels")
        assert [m.get("translate") for m in got] == ["commands.setblock.success", "commands.experience.set.levels.success.single"], got
        pass_ticks((a, b), lambda _, n=n: b.xp and b.xp[2] == n + 3, ticks=3)
    run_command(a, "tick unfreeze")


@test()
def engine_who_clicks_a_sign_is_told_by_name(srv: Server):
    """SignBlockEntity.createCommandSourceStack: the player runs what its line says, and CommandSource.NULL is told of it. So nothing is
    said of what the command did or could not do - but what is said to who runs it is ("sendSystemMessage: player = getPlayer()"):
    `/version`, and the copy of a whisper."""
    a, put, _, _ = block_start(srv)
    sign = (8, -60, 12)
    told = {"version": lambda m: m[0] == tr("commands.version.header") and len(m) == 9 + 1,
            "setblock 9 -58 12 stone": lambda m: not m, "kill @e[type=pig]": lambda m: not m}
    for n, (line, right) in enumerate(told.items()):
        put(sign, "air")
        put(sign, 'oak_sign[rotation=8]{allow_op_features:1b,front_text:{messages:['
                  '{text:"x",click_event:{action:"run_command",command:"/%s"}},"","",""]}}' % line)
        mark = len(a.chat)
        click(a, sign, 2, seq=n + 1)
        blocks = collect(a)
        assert right(a.said(mark)), (line, a.said(mark))
        assert ((9, -58, 12) in blocks) == line.startswith("setblock"), (line, blocks)
    put(sign, "air")
    put(sign, 'oak_sign[rotation=8]{allow_op_features:1b,front_text:{messages:['
              '{text:"x",click_event:{action:"run_command",command:"msg @s hello"}},"","",""]}}')
    mark = len(a.chat)
    click(a, sign, 2, seq=9)
    collect(a)
    kinds = [entry for entry in a.chat[mark:] if entry[0] != "system"]
    assert len(kinds) == 2, a.chat[mark:]


# ----------------------------------------------------------------------------- /execute

ENGINE_PASS, ENGINE_FAIL = "commands.execute.conditional.pass", "commands.execute.conditional.fail"


def _engine_where(c: Client, stages: str) -> tuple:
    """Where the source of a line stands and how it is turned behind these parts of `/execute`: the marker that it puts there tells."""
    said = run_command(c, " ".join(["execute", *stages.split(), "run tp @e[tag=probe] ~ ~ ~ ~ ~"]))["said"]
    assert [m.get("translate") for m in said] == ["commands.teleport.success.location.single"], (stages, said)
    read = lambda of: [float(v) for v in re.findall(r"(-?[0-9.]+(?:E-?[0-9]+)?)[df]", shown(said_one(c, f"data get entity @e[tag=probe,limit=1] {of}")["with"][1]))]  # noqa: E731
    return tuple(read("Pos")), tuple(read("Rotation"))


@test()
def engine_execute_moves_who_runs_a_line(srv: Server):
    """The stages of `/execute` that make another source: where it stands, how it is turned, whose eyes it looks out of, who it is. (Each of them
    in many ways is compared with vanilla: tools/vanilla/record_steps/engine.py.)"""
    a, put, _, _ = block_start(srv)
    run_command(a, "tp @s 8.5 -60 8.5 90 30")
    for line in ('marker 4.5 -60 4.5 {Tags:["probe"]}', 'armor_stand 2.5 -59 8.5 {Tags:["post"],Rotation:[45f,10f],NoGravity:1b}'):
        assert said_one(a, "summon " + line)["translate"] == "commands.summon.success", line
    here, turned = (8.5, -60.0, 8.5), (90.0, 30.0)
    post = (2.5, -59.0, 8.5)
    for stages, (pos, rot) in {
            "at @s": (here, turned), "at @e[tag=post]": (post, (45.0, 10.0)), "positioned as @e[tag=post]": (post, turned), "rotated as @e[tag=post]": (here, (45.0, 10.0)),
            "as @e[tag=post]": (here, turned), "as @e[tag=post] at @s": (post, (45.0, 10.0)), "positioned 1 2 3": ((1.5, 2.0, 3.5), turned),
            "positioned ~1 ~2 ~-0.5": ((9.5, -58.0, 8.0), turned), "rotated 0 0 positioned ^1 ^2 ^3": ((9.5, -58.0, 11.5), (0.0, 0.0)), "rotated 10 ~5": (here, (10.0, 35.0)),
            "positioned 12.7 -58.2 -3.5 align xz": ((12.0, -58.2, -4.0), turned), "anchored eyes positioned ^ ^ ^": ((8.5, -60 + 1.62, 8.5), turned),
            "anchored eyes positioned ~ ~ ~ positioned ^ ^ ^": (here, turned), "facing 8.5 -60 20.5": (here, (0.0, 0.0)), "facing 8.5 0 8.5": (here, (-90.0, -90.0)),
            "anchored eyes facing 8.5 -60 20.5": (here, (0.0, math.degrees(math.atan2(1.62, 12)))),
            "facing entity @e[tag=post] eyes": (here, (90.0, -math.degrees(math.atan2(1 + 1.7775, 6)))), "": (here, turned)}.items():
        got = _engine_where(a, stages)
        assert all(abs(x - y) < 0.01 for x, y in zip(got[0] + got[1], pos + rot)) and len(got[0] + got[1]) == 5, (stages, got, (pos, rot))
    # Who it is, by who speaks; and who is told what the line does, which is who typed it.
    mark = len(a.chat)
    run_command(a, "execute as @e[tag=post] run say it is me")
    assert "entity.minecraft.armor_stand" in str(a.chat[mark:]) and "it is me" in str(a.chat[mark:]), a.chat[mark:]
    # A column of what stops which height: stone, leaves and a string on them.
    for y, block in ((-57, "stone"), (-56, "oak_leaves[persistent=true]"), (-55, "tripwire")):
        put((12, y, 12), block)
    for kind, y in (("world_surface", -54), ("ocean_floor", -55), ("motion_blocking", -55), ("motion_blocking_no_leaves", -56)):
        assert _engine_where(a, f"positioned 12.25 0.0 12.75 positioned over {kind}")[0] == (12.25, float(y), 12.75), kind
    assert said_one(a, "execute positioned 3000000 0 3000000 positioned over world_surface run say no") == failure(tr("argument.pos.unloaded"))
    # What it makes runs the rest of the line.
    assert said_one(a, "execute positioned 5.5 -60 5.5 summon marker run tag @s add made")["translate"] == "commands.tag.add.success.single"
    assert said_one(a, "execute if entity @e[tag=made,x=5.5,y=-60,z=5.5,distance=..0.01]") == tr(ENGINE_PASS + "_count", 1)
    assert said_one(a, "execute summon player run say no") == failure(tr("entity.not_summonable", "minecraft:player"))


@test()
def engine_execute_asks_whose_and_on_whom(srv: Server):
    """`on`: whose it is, who leads it, on whom it sits and who sits on it, who shot it - each the one who runs the rest of the line, or nobody."""
    a = block_start(srv)[0]
    me = "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid("Alice")))
    run_command(a, "tag @s add me")
    for line in (f"wolf 2 -60 2 {{Tags:[wolf],Owner:{me},NoAI:1b}}", f"arrow 2 -50 6 {{Tags:[arrow],Owner:{me},NoGravity:1b}}",
                 "oak_boat 6 -60 2 {Tags:[boat],Passengers:[{id:cow,Tags:[cow],NoAI:1b},{id:pig,Tags:[pig],NoAI:1b}]}", f"sheep 12 -60 2 {{Tags:[sheep],NoAI:1b,leash:{{UUID:{me}}}}}"):
        assert said_one(a, "summon " + line)["translate"] == "commands.summon.success", line
    settle(a)
    run_command(a, "damage @e[tag=sheep,limit=1] 1 player_attack by Alice")

    def tags(who: str, whose: str) -> list:
        return sorted(shown(x) for m in run_command(a, f"execute as @e[tag={who}] on {whose} run tag @s list")["said"] for x in m["with"][2:])
    assert tags("wolf", "owner") == tags("arrow", "origin") == tags("sheep", "leasher") == tags("sheep", "attacker") == ["me"]
    assert tags("cow", "vehicle") == tags("pig", "vehicle") == ["boat"] and tags("boat", "passengers") == ["cow", "pig"]
    for who, whose in (("boat", "controller"), ("wolf", "origin"), ("cow", "owner"), ("boat", "target"), ("wolf", "vehicle"), ("cow", "passengers"), ("arrow", "attacker")):
        assert tags(who, whose) == [], (who, whose)
    assert run_command(a, "execute on vehicle run say no")["said"] == []


@test()
def engine_execute_asks_before_it_runs(srv: Server):
    """`if` and `unless`: all there is to a line they answer - with how many it was, where they count -, and in front of a command they let it be run
    or not. What is wrong with one is said by the first kind alone: a condition is a fork, and an error behind a fork is told to nobody."""
    a, put, _, _ = block_start(srv)
    put((4, -60, 4), 'chest{Items:[{Slot:2b,id:"minecraft:diamond",count:3},{Slot:3b,id:"minecraft:stone",count:5}]}')
    for x in (6, 9):
        put((x, -60, 4), "oak_stairs[facing=west]")
    for tag in ("one", "two", "two"):
        run_command(a, f'summon marker 2 -60 2 {{Tags:["{tag}"]}}')
    for line in ("scoreboard objectives add a dummy", "scoreboard players set #x a 5", "scoreboard players set #y a 7", "stopwatch create t:w"):
        assert len(run_command(a, line)["said"]) == 1, line
    yes, counts, no, wrong = lambda: tr(ENGINE_PASS), lambda n: tr(ENGINE_PASS + "_count", n), lambda: failure(tr(ENGINE_FAIL)), lambda *what: failure(tr(*what))
    cases = {"block 4 -60 4 chest": yes(), "block 4 -60 4 stone": no(), 'block 4 -60 4 chest{Items:[{Slot:2b}]}': yes(), "block 3000000 0 3000000 stone": wrong("argument.pos.unloaded"),
             "block 4 3000 4 stone": wrong("argument.pos.outofworld"), "biome ~ ~ ~ plains": yes(), "biome ~ ~ ~ #minecraft:is_ocean": no(), "loaded ~ ~ ~": yes(),
             "loaded 3000000 0 3000000": no(), "dimension overworld": yes(), "dimension the_end": no(), "dimension a:b": wrong("argument.dimension.invalid", "a:b"),
             "score #x a matches 3..5": yes(), "score #x a > #y a": no(), "score #x a <= #y a": yes(), "score #none a matches 0": no(), "score #x b matches 5": wrong("arguments.objective.notFound", "b"),
             "blocks 6 -60 4 6 -60 5 9 -60 4 all": counts(2), "blocks 6 -60 4 6 -60 5 9 -60 4 masked": counts(1), "blocks 6 -60 4 6 -60 5 9 -60 3 all": no(),
             "blocks 0 -60 0 31 -28 31 0 -60 0 all": wrong("commands.execute.blocks.toobig", 32768, mc.Long(33792)), "entity @e[tag=two]": counts(2), "entity @e[tag=none]": no(),
             "stopwatch t:w 0..": yes(), "stopwatch t:w 1000..": no(), "stopwatch t:x 0..": wrong("commands.stopwatch.does_not_exist", "t:x"), "data block 4 -60 4 Items[]": counts(2),
             "data block 4 -60 5 Items": wrong("commands.data.block.invalid"), "data entity @e[tag=one,limit=1] Tags[]": counts(1), "data entity @e[tag=none,limit=1] Tags": wrong("argument.entity.notfound.entity"),
             "data entity @s none": no(), "items block 4 -60 4 container.* *": counts(8), "items block 4 -60 4 container.* diamond": counts(3), "items block 4 -60 4 container.* apple": no(),
             "slots block 4 -60 4 container.*": counts(27), "slots entity @s hotbar.*": counts(9), "items block 4 -60 5 container.* *": wrong("commands.item.source.not_a_container", 4, -60, 5)}
    unless = {tr(ENGINE_PASS)["translate"]: lambda m: failure(tr(ENGINE_FAIL)), ENGINE_PASS + "_count": lambda m: failure(tr(ENGINE_FAIL + "_count", m["with"][0]))}
    for what, answer in cases.items():
        got = said_one(a, "execute if " + what)
        assert got == answer, (what, got, answer)
        good, bad = "translate" in answer, answer.get("extra", [{}])[0].get("translate", "") not in ("", ENGINE_FAIL)
        other = unless[answer["translate"]](answer) if good else answer if bad else tr(ENGINE_PASS)
        got = said_one(a, "execute unless " + what)
        assert got == other, (what, got, other)
        for word, runs in (("if", good), ("unless", not good and not bad)):
            mark = len(a.chat)
            assert run_command(a, f"execute {word} {what} run say so")["said"] == [], what
            assert len(a.chat) - mark == int(runs), (word, what, a.chat[mark:])


@test()
def engine_execute_stores_what_comes_of_a_line(srv: Server):
    """`store`: what the command came to, or whether it did anything, into the score of everybody named and into a boss bar - when it is done; of a line
    that has forked for each of its sources, and of one that nobody is left of never."""
    a = block_start(srv)[0]
    for line in ("scoreboard objectives add a dummy", "scoreboard players set #seven a 7", 'bossbar add t:b "x"'):
        assert len(run_command(a, line)["said"]) == 1, line
    for n in range(3):
        run_command(a, 'summon marker 2 -60 2 {Tags:["three"]}')
    score = lambda who: said_one(a, f"scoreboard players get {who} a")["with"][1]  # noqa: E731
    for what, result, success in (("run scoreboard players get #seven a", 7, 1), ("run scoreboard players get #none a", 0, 0), ("if entity @e[tag=three]", 3, 1), ("if entity @e[tag=none]", 0, 0),
                                  ("as @e[tag=none] run say no", -1, -1), ("run return 12", 12, 1), ("run return fail", 0, 0), ("as @e[tag=three] run scoreboard players add #n a 2", 6, 1)):
        for who in ("#r", "#s"):
            run_command(a, f"scoreboard players set {who} a -1")
        run_command(a, f"execute store result score #r a store success score #s a {what}")
        assert (score("#r"), score("#s")) == (result, success), (what, score("#r"), score("#s"))
    run_command(a, "execute store result score @e[tag=three] a run scoreboard players get #seven a")
    assert score("@e[tag=three,limit=1]") == 7
    assert said_one(a, "execute store result score #r none run say no") == failure(tr("arguments.objective.notFound", "none"))
    run_command(a, "execute store result bossbar t:b value run scoreboard players get #seven a")
    assert said_one(a, "bossbar get t:b value")["with"][1] == 7
    assert said_one(a, "execute store result bossbar t:c max run say no") == failure(tr("commands.bossbar.unknown", "t:c"))
    # A score that no command may write: the run is over there, and who began it is told that it failed.
    run_command(a, "scoreboard objectives add h health")
    mark = len(a.chat)
    said = run_command(a, "execute as @e[tag=three] store result score @s h run say once")["said"]
    assert [m["extra"][0]["translate"] for m in said if "extra" in m] == ["command.failed"] and len(a.chat) - mark == 2, a.chat[mark:]
    assert len(run_command(a, "say on")["said"]) == 0 and len(a.chat) - mark == 3


@test()
def engine_an_error_behind_a_fork_is_told_to_nobody(srv: Server):
    """CommandSourceStack.handleError: of a line that has forked nobody hears what is wrong with one of its sources, and the others go on. The limit of
    how many it may be, of which who began it is told if it has not; and the limit of how many commands a run may be, of which nobody is."""
    a = block_start(srv)[0]
    run_command(a, "scoreboard objectives add a dummy")
    for n in range(3):
        run_command(a, 'summon marker 2 -60 2 {Tags:["three"]}')
    too_much = "give @s diamond_sword 101"
    assert said_one(a, "execute positioned ~ ~ ~ run " + too_much)["extra"][0]["translate"] == "commands.give.failed.toomanyitems"
    for line in ("execute as @s run " + too_much, "execute if entity @s run " + too_much, "execute as @e[tag=three] run give @s stone", "execute at @s in a:b run say no",
                 "execute as @s store result score #r none run say no", "execute as @e[tag=three] unless entity @s"):
        assert run_command(a, line)["said"] == [], line
    said = run_command(a, "execute as @e[tag=three] run scoreboard players add @s a 1")["said"]
    assert [m["translate"] for m in said] == ["commands.scoreboard.players.add.success.single"] * 3, said
    run_command(a, "gamerule minecraft:max_command_forks 3")
    count = lambda line: len(run_command(a, line)["said"])  # noqa: E731
    assert count("execute as @e[tag=three] run scoreboard players add @s a 1") == 0
    assert count("execute as @e[tag=three,limit=2] run scoreboard players add @s a 1") == 2
    run_command(a, "gamerule minecraft:max_command_forks 1")
    assert said_one(a, "execute positioned ~ ~ ~ run scoreboard players add @s a 1") == failure(tr("command.forkLimit", 1))
    assert count("execute run scoreboard players add @s a 1") == 1
    run_command(a, "gamerule minecraft:max_command_forks 65536")
    # `as`, and two of the three.
    run_command(a, "gamerule minecraft:max_command_sequence_length 3")
    assert count("execute as @e[tag=three] run scoreboard players add @s a 1") == 2
    run_command(a, "gamerule minecraft:max_command_sequence_length 65536")


@test()
def engine_a_command_block_counts_every_fork(srv: Server):
    """BaseCommandBlock.performCommand's callback: "if (success) successCount++", once for each source of a line that has forked."""
    a, put, _, _ = block_start(srv)
    for n in range(3):
        run_command(a, f'summon marker 2 -60 2 {{Tags:["three","n{n}"]}}')
    for line, count in (("execute as @e[tag=three] run say hi", 3), ("execute as @e[tag=three] run kill @e[tag=none]", 0), ("execute if entity @e[tag=three]", 1), ("execute if entity @e[tag=none]", 0),
                        ("execute as @e[tag=three] if entity @s[tag=n1] run say it", 1), ("execute as @e[tag=none] run say no", 0), ("say hi", 1), ("return fail", 0), ("return 0", 1)):
        put((4, -60, 4), f'command_block{{Command:"{line}"}}')
        put((4, -59, 4), "redstone_block")
        settle(a)
        assert block_data(srv, (4, -60, 4), "SuccessCount") == str(count), line
        put((4, -59, 4), "air"), put((4, -60, 4), "air")


@test()
def engine_execute_goes_where_its_sources_are(srv: Server):
    """A line that begins in one dimension and forks into two: whom its selectors name in either, what a stage asks of the level a source is in, or of
    somebody who is elsewhere, and the command for each - one after the other, all of it done when it is answered."""
    a, b = _engine_start(srv)
    bob = player_name("Bob")
    for x in (2, 3):
        assert _engine_at_once(a, ENGINE_THERE + f'summon marker {x} 70 2 {{Tags:["there","all"]}}')[0]["translate"] == "commands.summon.success"
    assert _engine_at_once(a, 'summon marker 2 -60 2 {Tags:["here","all"]}', "scoreboard objectives add n dummy")[0]["translate"] == "commands.summon.success"
    keys = lambda *lines: [m.get("translate") or m["extra"][0]["translate"] for m in _engine_at_once(a, *lines)]  # noqa: E731
    got = _engine_at_once(a, "execute as @e[tag=there] at @s if block ~ ~-1 ~ stone run setblock ~ ~3 ~ glass", ENGINE_THERE + "execute if block 2 73 2 glass", "execute if block 2 73 2 glass",
                          "execute as @e[tag=all] at @s unless block ~ ~-1 ~ stone run setblock ~ ~3 ~ glass", "execute if block 2 -57 2 glass")
    assert got == [tr("commands.setblock.success", 2, 73, 2), tr("commands.setblock.success", 3, 73, 2), tr(ENGINE_PASS), failure(tr(ENGINE_FAIL)), tr("commands.setblock.success", 2, -57, 2), tr(ENGINE_PASS)], got
    assert _engine_at_once(a, "execute if entity @e[tag=all]", ENGINE_THERE + "execute if entity @e[tag=all,distance=..200]") == [tr(ENGINE_PASS + "_count", 3), tr(ENGINE_PASS + "_count", 2)]
    # Of Bob, who is there: where they stand, what they are and have, their score.
    mark = len(a.chat)
    run_command(b, "give @s diamond 5"), run_command(b, "tp @s 8.5 70 8.5 0 0")
    pass_ticks((a, b), lambda _: len([m for m in a.said(mark) if m.get("translate") == "chat.type.admin"]) == 2)    # (which Alice reads, a loop later)
    got = _engine_at_once(a, "execute at Bob run setblock ~ ~-1 ~ gold_block", "execute positioned as Bob run setblock ~ ~ ~ gold_block", ENGINE_THERE + "execute if block 8 69 8 gold_block",
                          "execute if entity Bob", "execute if items entity Bob container.* diamond", "execute if data entity Bob Inventory[]", "execute as Bob store result score @s n run experience query @s levels",
                          "execute as Bob if score @s n matches 0..", "scoreboard players get Bob n")
    assert [m.get("translate") for m in got] == ["commands.setblock.success"] * 2 + [ENGINE_PASS, ENGINE_PASS + "_count", ENGINE_PASS + "_count", ENGINE_PASS + "_count", "commands.experience.query.levels",
                                                                                      ENGINE_PASS, "commands.scoreboard.players.get.success"], got
    assert got[0]["with"] == [8, 69, 8] and got[1]["with"] == [8, 70, 8] and got[4]["with"] == [5], got
    # A stage may be done elsewhere too.
    got = _engine_at_once(a, "execute in minecraft:the_nether positioned 5.5 0 5.5 positioned over world_surface run setblock ~ ~ ~ diamond_block",
                          "execute in minecraft:the_nether positioned 6 70 6 summon marker run tag @s add made", "execute at @e[tag=made] if dimension the_nether", "execute as @e[tag=made] if dimension the_nether",
                          "execute in minecraft:the_nether if blocks 5 70 5 5 70 5 6 70 6 all")
    assert got[0] == tr("commands.setblock.success", 5, 70, 5) and got[1]["translate"] == "commands.tag.add.success.single", got
    # (`as` leaves it in the overworld, so the fourth line is no - which a line that forks tells nobody.)
    assert got[2:] == [tr(ENGINE_PASS), failure(tr(ENGINE_FAIL))], got
    # Everybody is asked, whoever it is about says so by name: and what each did to themselves is their own.
    assert keys("execute as @a run experience add @s 3 levels") == ["commands.experience.add.levels.success.single"] * 2
    assert _engine_at_once(a, "execute as @a run experience query @s levels") == [tr("commands.experience.query.levels", player_name("Alice"), 3), tr("commands.experience.query.levels", bob, 3)]
    assert keys("execute as @e[tag=there] run give @s stone", "execute as @e[tag=all] run kill @s") == ["commands.kill.success.single"] * 3


# ----------------------------------------------------------------------------- functions: a pack on the disk (scenarios/packs.py has how)

def _engine_functions(srv: Server, files: dict) -> Client:
    """Alice, an operator, on a server with these functions, by their names in `e:` (one that begins with '#' is a tag, one that ends in `.json` a file of `data/e/` as it
    stands), an objective `n`, and three markers."""
    a = _packs_op(srv)
    _packs_write(srv.world, "engine", {(f"e/tags/function/{name[1:]}.json" if name[0] == "#" else f"e/{name}" if name.endswith(".json") else f"e/function/{name}.mcfunction"): lines
                                       for name, lines in files.items()})
    _packs_ask(a, "reload", "datapack list available", answers=2)
    run_command(a, "scoreboard objectives add n dummy")
    for n in range(3):
        run_command(a, f'summon marker 2 -60 2 {{Tags:["three","n{n}"]}}')
    return a


def _engine_calls(c: Client, line: str, *scores: str) -> tuple:
    """What a line says, and these scores behind it (nothing: 0), which are taken away."""
    said = run_command(c, line)["said"]
    got = []
    for who in scores:
        m = said_one(c, f"scoreboard players get {who} n")
        got.append(m["with"][1] if "translate" in m else None)
        run_command(c, f"scoreboard players reset {who} n")
    return said, *got


ENGINE_ADDS = "scoreboard players add #n n "


@test()
def engine_a_function_runs_its_lines_where_it_is_called(srv: Server):
    """`/function`: each line in its turn, whatever comes of the one before it, with a gamemaster's rights and nobody told what they answer; for each source
    of a line that has forked, one function whole before the next; of a tag all it holds. What it could not find, or fill in, is said."""
    a = _engine_functions(srv, {
        "two": ["# nothing", ENGINE_ADDS + "1", "function e:three", ENGINE_ADDS + "100"], "three": [ENGINE_ADDS + "10"], "wrong": [ENGINE_ADDS + "1", "give @s diamond_sword 101", "kill @e[tag=none]", ENGINE_ADDS + "1"],
        "speaks": ["say it", 'tellraw @a {"text":"and this"}'], "empty": [], "at": ["setblock ~ ~2 ~ glass"], "#pair": ["e:three", "e:two"], "#none": [],
        "order": [f"{ENGINE_ADDS}1", "execute as @e[tag=three] run function e:doubles", ENGINE_ADDS + "1"], "doubles": ["scoreboard players operation #n n += #n n", ENGINE_ADDS + "3"],
        "kills": ["tag @s add dying", "kill @s", ENGINE_ADDS + "1", "say gone"]})
    one = lambda name: tr("commands.function.scheduled.single", f"e:{name}")  # noqa: E731
    assert _engine_calls(a, "function e:two", "#n") == ([one("two")], 111)
    assert _engine_calls(a, "function e:wrong", "#n") == ([one("wrong")], 2)
    assert _engine_calls(a, "function e:empty", "#n") == ([one("empty")], None)
    assert _engine_calls(a, "function #e:pair", "#n") == ([tr("commands.function.scheduled.multiple", {"text": "", "extra": ["e:three", {"text": ", ", "color": "gray"}, "e:two"]})], 121)
    assert _engine_calls(a, "function e:order", "#n")[1] == ((1 * 2 + 3) * 2 + 3) * 2 + 3 + 1
    assert _engine_calls(a, "execute as @e[tag=three] run function e:three", "#n") == ([one("three")] * 3, 30)
    for line, why in (("function e:nothing", tr("arguments.function.unknown", "e:nothing")), ("function #e:none", tr("commands.function.scheduled.no_functions", "e:none")),
                      ("function #e:nothing", tr("arguments.function.tag.unknown", "e:nothing")), ("schedule function #e:nothing 5", tr("arguments.function.tag.unknown", "e:nothing"))):
        assert said_one(a, line) == failure(why), line
    assert run_command(a, "execute as @s run function e:nothing")["said"] == []
    mark = len(a.chat)
    run_command(a, "function e:speaks")
    assert [entry[0] for entry in a.chat[mark:]].count("system") == 2 and "it" in str(a.chat[mark + 1]) and "and this" in str(a.chat[mark + 2]), a.chat[mark:]
    assert run_command(a, "execute positioned 6 -60 6 run function e:at")["blocks"] == {(6, -58, 6): mc.BLOCK["kGlass"]}
    # Whoever runs it may be gone before it is done.
    mark = len(a.chat)
    assert _engine_calls(a, "execute as @e[tag=n0] run function e:kills", "#n")[1] == 1
    assert "entity.minecraft.marker" in str(a.chat[mark:]) and "gone" in str(a.chat[mark:]), a.chat[mark:]


@test()
def engine_a_function_returns(srv: Server):
    """`/return`: the function is over there, and what it came to is told to who called it, to `store`, to `if function`; `return run` hands on what its
    command came to - of a line that forks that of the first -, and is a failure where nobody was left to run it."""
    a = _engine_functions(srv, {
        "five": [ENGINE_ADDS + "1", "return 5", ENGINE_ADDS + "1"], "fails": ["return fail", ENGINE_ADDS + "1"], "none": [ENGINE_ADDS + "1"], "nought": ["return 0"],
        "runs": ["return run function e:five", ENGINE_ADDS + "1"], "wrong": ["return run scoreboard players get #none n", ENGINE_ADDS + "1"],
        "first": ["return run execute as @e[tag=three] run scoreboard players add #n n 1", ENGINE_ADDS + "100"], "nobody": ["return run execute as @e[tag=none] run say no", ENGINE_ADDS + "1"],
        "not": ["execute as @e[tag=none] run return 3", ENGINE_ADDS + "1", "return 4"], "deep": ["function e:five", ENGINE_ADDS + "10", "return 6"],
        "#all": ["e:none", "e:five", "e:fails", "e:five", "e:deep"], "each": ["return run function #e:all"], "is_one": ["return run execute if entity @s[tag=n1]"]})
    result = lambda name, n: tr("commands.function.result", f"e:{name}", n)  # noqa: E731
    for name, came, n in (("five", 5, 1), ("fails", 0, None), ("none", None, 1), ("nought", 0, None), ("runs", 5, 1), ("wrong", 0, None), ("first", 1, 1), ("nobody", 0, None), ("not", 4, 1), ("deep", 6, 11), ("each", 5, 2)):
        said, adds = _engine_calls(a, f"function e:{name}", "#n")
        assert said == [tr("commands.function.scheduled.single", f"e:{name}")] + ([result(name, came)] if came is not None else []), (name, said)
        assert adds == n, (name, adds)
        _, r, s, _ = _engine_calls(a, f"execute store result score #r n store success score #s n run function e:{name}", "#r", "#s", "#n")
        assert (r, s) == ((None, None) if came is None else (came, int(name not in ("fails", "wrong", "nobody")))), (name, r, s)
        for word, runs in (("if", bool(came)), ("unless", not came)):
            mark = len(a.chat)
            run_command(a, f"execute {word} function e:{name} run say so")
            assert len(a.chat) - mark == int(runs), (word, name, a.chat[mark:])
        run_command(a, "scoreboard players reset #n n")
    # All that a tag holds - each of them once, however often it names one -: what they came to together. One that a condition picks by a function of its own.
    assert _engine_calls(a, "execute store result score #r n run function #e:all", "#r")[1] == 5 + 0 + 6
    run_command(a, "scoreboard players reset #n n")
    assert _engine_calls(a, "execute as @e[tag=three] if function e:is_one run scoreboard players add #n n 1", "#n")[1] == 1


@test()
def engine_a_macro_is_filled_in(srv: Server):
    """MacroFunction: a line with a '$' is made of what the function is called with - typed, or out of a block, an entity, a storage -, a number without
    its letter; one that is no command then is said, and nothing of the function is run."""
    a = _engine_functions(srv, {"says": [ENGINE_ADDS + "1", '$tellraw @a "<$(a)> <$(b)>"'], "sets": [ENGINE_ADDS + "1", "$scoreboard players set #v n $(v)", "$return $(v)"], "plain": [ENGINE_ADDS + "1"]})
    told = lambda line: run_command(a, line)["said"]  # noqa: E731
    one = lambda name: tr("commands.function.scheduled.single", f"e:{name}")  # noqa: E731
    assert told("function e:says {a:1b,b:\"x y\"}") == [one("says"), "<1> <x y>"]
    assert told("function e:says {a:0.5d,b:[1,2]}") == [one("says"), "<.5> <[1,2]>"]
    assert _engine_calls(a, "function e:sets {v:12}", "#v")[1] == 12
    run_command(a, "scoreboard players reset #n n")
    # ("catch (FunctionInstantiationException)": the answer that it runs has been given by then)
    for line, why in (("function e:says", tr("commands.function.error.missing_arguments", "e:says")), ("function e:says {a:1}", tr("commands.function.error.missing_argument", "e:says", "b"))):
        said, n = _engine_calls(a, line, "#n")
        assert said == [one("says"), failure(tr("commands.function.instantiationFailure", "e:says", why))] and n is None, (said, n)
    said, n = _engine_calls(a, "function e:sets {v:x}", "#n")
    assert said[1]["extra"][0]["with"][1]["translate"] == "commands.function.error.parse" and n is None, said
    run_command(a, 'setblock 4 -60 4 chest{Items:[{Slot:2b,id:"minecraft:diamond",count:3}]}')
    assert told("function e:says with block 4 -60 4 Items[0]")[1]["extra"][0]["with"][1] == tr("commands.function.error.missing_argument", "e:says", "a")
    assert said_one(a, "function e:says with block 4 -60 4 Items") == failure(tr("commands.function.error.argument_not_compound", "LIST"))
    assert said_one(a, "function e:says with block 4 -60 4 none") == failure(tr("arguments.nbtpath.nothing_found", "none"))
    assert said_one(a, "function e:says with block 4 -60 5") == failure(tr("commands.data.block.invalid"))
    assert told("function e:plain with entity @s") == [one("plain")]


@test()
def engine_a_function_reaches_every_dimension(srv: Server):
    """A function that works in two dimensions, for everybody in either: every line of it finds what the one before it did, wherever that was, and all of it
    is done when it is answered."""
    a, b = _engine_start(srv)
    _packs_write(srv.world, "engine", {"e/function/all.mcfunction": [
        ENGINE_THERE + "setblock 5 72 5 gold_block", ENGINE_THERE + "execute if block 5 72 5 gold_block run setblock 5 73 5 stone", "execute at @a run setblock ~ ~4 ~ glass", "execute as @a run function e:each",
        "execute store result score #n n if entity @e[tag=mine]", "execute as @e[tag=mine] run scoreboard players add #n n 10", "kill @e[tag=mine]"],
        "e/function/each.mcfunction": ["experience add @s 1 levels", "execute at @s run summon marker ~ ~ ~ {Tags:[mine]}", "return 1"]})
    _packs_ask(a, "reload", "datapack list available", answers=2)
    run_command(a, "scoreboard objectives add n dummy"), run_command(a, "tp @s 8.5 -60 8.5")
    before = a.xp[2] if a.xp else 0
    got = _engine_at_once(a, "function e:all", "scoreboard players get #n n", ENGINE_THERE + "execute if block 5 73 5 stone", ENGINE_THERE + "execute if block 8 74 8 glass", "execute if block 8 -56 8 glass",
                          "execute if entity @e[tag=mine]", "experience query Bob levels")
    assert got[0] == tr("commands.function.scheduled.single", "e:all") and got[1]["with"][1] == 22, got
    assert got[2:6] == [tr(ENGINE_PASS)] * 3 + [failure(tr(ENGINE_FAIL))], got
    pass_ticks((a, b), lambda _: a.xp and a.xp[2] == before + 1 and b.xp and b.xp[2] == got[6]["with"][1])


@test()
def engine_what_a_command_begins_elsewhere_is_of_the_same_run():
    """Commands.executeCommandInContext: a function that a command begins is a part of the run that is under way. It comes behind the command, when that has told whoever asked what it came to, and before the
    next line. Here it is another dimension's game that begins it: `/test stop`, in a function that is run in the nether, ends a test of the overworld, whose environment has a function for its end. That game
    may be in the middle of a run of its own, too, which waits for the floor: a command block of the overworld reaches into the nether with every tick."""
    with _PacksWorld() as w:
        _test_pack(w.path)
        _packs_write(w.path, "tests", {
            "my/function/down.mcfunction": ["scoreboard players add down n 1", "scoreboard players operation #seen n = #r n", "execute if dimension overworld run scoreboard players add #there n 1"],
            "my/function/stops.mcfunction": ["scoreboard players set #r n 7", "execute store result score #r n run test stop", "scoreboard players add #r n 10"],
            "my/function/reaches.mcfunction": [ENGINE_THERE + "setblock 3 90 3 stone", ENGINE_THERE + "setblock 3 90 3 air"] * 20})
        srv = w.start()
        a = _packs_op(srv)
        run_command(a, "scoreboard objectives add n dummy"), run_command(a, "gamerule minecraft:command_block_output false")
        cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 70 8.5")
        for turn in range(1, 7):
            if turn == 4:
                said_one(a, 'execute in minecraft:overworld run setblock 4 -60 12 repeating_command_block{auto:1b,Command:"function my:reaches"}')
            _test_says(a, "execute in minecraft:overworld run test run my:slow", "commands.test.batch.starting")
            got = _engine_at_once(a, "function my:stops", *(f"scoreboard players get {who} n" for who in ("#r", "down", "#seen", "#there")))
            assert [m["with"][1] for m in got[-4:]] == [11, turn, 1, turn], (turn, got)


@test()
def engine_a_reward_from_another_dimension_is_of_the_same_run(srv: Server):
    """AdvancementRewards.grant in the middle of a run (Commands.executeCommandInContext): the function that an advancement gives comes behind the command that granted it and ahead of the next line. Bob is in the
    nether, whose game grants his and gives his reward: that comes back into the run of who asked, is run for him where he is, and is done when the line is answered."""
    a, b = _engine_start(srv)
    _packs_write(srv.world, "engine", {
        "e/function/grants.mcfunction": ["scoreboard players set #n n 5", "advancement grant @a only e:reward", ENGINE_ADDS + "1", "advancement revoke @a only e:reward", "return 7"],
        "e/function/rewarded.mcfunction": ["execute at @s run setblock ~ ~4 ~ glass", "scoreboard players operation #seen n += #n n", "scoreboard players add #times n 1",
                                           "execute if dimension the_nether run scoreboard players add #there n 1"],
        "e/advancement/reward.json": json.dumps({"criteria": {"it": {"trigger": "minecraft:impossible"}}, "rewards": {"function": "e:rewarded"}})})
    _packs_ask(a, "reload", "datapack list available", answers=2)
    run_command(a, "scoreboard objectives add n dummy"), run_command(a, "tp @s 8.5 -60 8.5")
    for turn in (1, 2, 3):
        got = _engine_at_once(a, "function e:grants", *(f"scoreboard players get {who} n" for who in ("#n", "#times", "#seen", "#there")), "execute if block 8 -56 8 glass",
                              ENGINE_THERE + "execute if block 8 74 8 glass")
        assert got[:2] == [tr("commands.function.scheduled.single", "e:grants"), tr("commands.function.result", "e:grants", 7)], got
        assert [m["with"][1] for m in got[2:6]] == [6, 2 * turn, 10 * turn, turn], (turn, got)      # (each of the two saw five: the next line had not been run)
        assert got[6:] == [tr(ENGINE_PASS)] * 2, (turn, got)


@test()
def engine_a_typed_line_waits_for_who_is_on_the_way(srv: Server):
    """Whoever is online is in PlayerList and in a level at every moment in vanilla. Here who goes through a portal is in no dimension until its other side is made, which is a worker's. A line that is typed
    and names them waits for that, with what the same one types behind it: each is answered in the order they were typed, with what it did, and never that there is no such player. (Two lines in each of the
    loops in which it happens, six times over: one of them comes at that moment.)"""
    a, b = srv.client(), srv.client()
    join(a, "Alice"), join(b, "Bob")
    a.expect("player_info_update")
    for c in (a, b):
        c.send("player_loaded")
    settle(a, b)
    make_op(srv, a, "Alice")
    for turn in range(6):
        at = 1000 * (turn + 1)
        b.order = []
        a.send("chat_command", mc.mc_str(f"execute in minecraft:overworld run tp Bob {at}.5 -60 4.5"))
        if turn:
            crossed(b, said=False)
            b.send("player_loaded")
        else:
            collect(b, teleports=[])
        b.sync_chunks(2, (at >> 4, 0))
        b.send("move_player_status_only", b"\x01")
        for _ in range(12):         # (a portal takes nobody who has crossed in the last ten: Player.getDimensionChangingDelay)
            pass_ticks((a, b), lambda _: True)
        b.order, mark = [], len(a.chat)
        lines = [f"execute in minecraft:overworld run setblock {at} -60 4 nether_portal"]
        for n in range(6):
            lines += [("give Bob stone 1", "effect give Bob speed 5", "execute at Bob run experience query Bob levels")[n % 3], "difficulty"]
        for n in range(0, len(lines), 2):
            a.send_together(*(("chat_command", mc.mc_str(line)) for line in lines[n:n + 2]))
            pass_ticks((a,), lambda _: True)
        crossed(b, said=False)
        b.send("player_loaded")
        heard = lambda: [m.get("translate") or m["extra"][0]["translate"] for m in a.said(mark)]  # noqa: E731
        pass_ticks((a, b), lambda _: heard().count("commands.difficulty.query") == 6, ticks=400)
        keys = heard()
        kinds = ["commands.give.success.single", "commands.effect.give.success.single", "commands.experience.query.levels"]
        assert keys == ["commands.setblock.success"] + [k for n in range(6) for k in (kinds[n % 3], "commands.difficulty.query")], (turn, keys)


@test(heavy=True, generate_nether_and_end="true", generate_structures="false")     # (so his other side takes its time)
def engine_a_line_that_waits_for_somebody_is_done_once(srv: Server):
    """Nothing of a typed line is done while it waits for who is on the way, and then all of it, once, whatever in it looked for them: its command, for the first of three sources; `if` and `unless`; whose data
    fills in a macro - and `store` is told then. One that has summoned something waits no more, or it would summon with every try. And it waits only for whom it looks for in the dimensions: a bar's players, whose
    scores, a team's members, whose name a text shows and who may come in is said by the list of who is online, and is answered while they are on the way."""
    a, b = _engine_functions(srv, {"says": ['$tellraw @a "<$(foodLevel)>"']}), srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    for line in ("forceload add 0 0", 'bossbar add x "X"', "team add t"):
        run_command(a, line)
    now = [("bossbar set x players Bob", "commands.bossbar.set.players.success.some"), ("bossbar set x players @s", "commands.bossbar.set.players.success.some"),
           ("scoreboard players add Bob n 1", "commands.scoreboard.players.add.success.single"), ("execute if score Bob n matches 1..", "commands.execute.conditional.pass"),
           ("team join t Bob", "commands.team.join.success.single"), ("team leave Bob", "commands.team.leave.success.single"), ('tellraw @s {selector:"Bob"}', "Bob"),
           ("whitelist add Bob", "commands.whitelist.add.success"), ("whitelist remove Bob", "commands.whitelist.remove.success")]
    later = [("execute as @e[tag=three] run give Bob stone 1", *["commands.give.success.single"] * 3), ("execute unless entity Bob run say gone",),
             ("execute if entity Bob", "commands.execute.conditional.pass_count"), ("execute if data entity Bob foodLevel", "commands.execute.conditional.pass_count"),
             ("execute store result score #l n run clear Bob stone 0", "commands.clear.test.single"), ("scoreboard players get #l n", "commands.scoreboard.players.get.success"),
             ("function e:says with entity Bob", "commands.function.scheduled.single", "<20>"), ('tellraw @s ["=",{nbt:"foodLevel",entity:"Bob"}]', "=20")]
    summons = ("execute summon marker run effect clear Bob", "?")  # (done or not, as they are there or not; but once)
    counts = ("execute if entity @e[type=marker,tag=!three,distance=..20]", "commands.execute.conditional.pass_count")

    def key(m) -> str:
        return m if isinstance(m, str) else m.get("translate") or m.get("text", "") + "".join(map(key, m.get("extra", ())))

    on_the_way = 0
    for turn in range(3):
        at = 1000 * (turn + 1)
        b.order, mark = [], len(a.chat)
        a.send_together(("chat_command", mc.mc_str(f"execute in minecraft:overworld run tp Bob {at}.5 -60 4.5")), ("chat_command", mc.mc_str(f"tp @s {at}.5 -60 8.5")))
        if turn:
            crossed(b, said=False)
            b.send("player_loaded")
        for c in (a, b):
            c.sync_chunks(2, (at >> 4, 0))
            c.send("move_player_status_only", b"\x01")
        pass_ticks((a, b), lambda _: of_type(a, "kPlayer") and len(a.said(mark)) == 2)
        for _ in range(12):         # (a portal takes nobody who has crossed in the last ten: Player.getDimensionChangingDelay)
            pass_ticks((a, b), lambda _: True)
        b.order, mark = [], len(a.chat)
        a.send("chat_command", mc.mc_str(f"setblock {at} -60 4 nether_portal"))
        pass_ticks((a,), lambda _: a.said(mark) and not of_type(a, "kPlayer"))
        lines = [summons, counts, *later, ("difficulty", "commands.difficulty.query")]
        mark = len(a.chat) + len(now)
        said = _engine_at_once(a, *(line for line, _ in now), behind=tuple(line for line, *_ in lines))
        assert [key(m) for m in said] == [k for _, k in now], (turn, said)
        crossed(b, said=False)
        b.send("player_loaded")
        log = srv.read_log()
        on_the_way += log.rfind(f"Alice: /{now[-1][0]}") < log.rfind("Bob arrives in minecraft:the_nether")
        pass_ticks((a, b), lambda _: "commands.difficulty.query" in map(key, a.said(mark)))
        said, wanted = a.said(mark), [k for _, *keys in lines for k in keys]
        got = ["?" if want == "?" else key(m) for m, want in zip(said, wanted)]
        assert got == wanted and len(said) == len(wanted), (turn, [key(m) for m in said], wanted)
        assert said[1]["with"] == [1], (turn, said[1])  # one marker
        stones = [m["with"] for m in said if key(m) in ("commands.clear.test.single", "commands.scoreboard.players.get.success")]
        assert (stones[0][0], stones[1][1]) == (3 * (turn + 1), 3 * (turn + 1)), (turn, stones)
    assert on_the_way, "Bob was there before the first of them was typed, each time: this says nothing"
    assert "gone" not in str(a.chat), a.chat


@test()
def engine_a_text_names_who_is_in_another_dimension(srv: Server):
    """SelectorContents.resolve and MessageArgument ask EntitySelector.findEntities, which looks for players among all that are online: a text and a message show them wherever they are, in the order they came -
    in `/tellraw`, `/title`, `/say`, a sign, of who runs the line -, but of a selector that keeps to the source's level those that are there."""
    a, b = _engine_start(srv)
    alice, bob = player_name("Alice"), player_name("Bob")
    both = {"text": "", "extra": [alice, {"text": ", ", "color": "gray"}, bob]}
    told = lambda line: run_command(a, line)["said"]  # noqa: E731
    for who, shown in (("Bob", bob), ("@a", both), ("@a[name=Bob]", bob), ("@a[name=!Bob]", alice), ("@a[limit=1]", alice), ("@a[gamemode=survival]", ""), ("@a[distance=0..]", alice), ("Carol", "")):
        assert told(f'tellraw @s {{selector:"{who}"}}') == [shown], who
    assert told('execute as Bob run tellraw Alice {selector:"@s"}') == [bob]
    assert told('execute in minecraft:the_nether run tellraw Alice {selector:"@a[distance=0..]"}') == [bob]
    assert told('title @s actionbar {selector:"@a"}')[0]["with"] == [alice]
    assert told('tellraw @a {selector:"@a"}') == [both]
    # ---- in what is said
    for line, shown in (("say <@a>", ["Alice", "Bob"]), ("say <@a[name=Bob]>", ["Bob"]), ("execute as Bob run say <@s>", ["Bob"]), ("me <@a[distance=0..]>", ["Alice"]), ("say <@a[limit=1]>", ["Alice"])):
        mark = len(a.chat)
        run_command(a, line)
        (m,) = [m[1]["message"] for m in a.chat[mark:] if m[0] != "system"]
        assert [n for n in ("Alice", "Bob") if f"'text': '{n}'" in str(m)] == shown, (line, m)
    # ---- on a sign, which is about those that are in its dimension - and of the others what they are called
    run_command(a, 'setblock 4 -60 4 oak_sign{allow_op_features:1b,front_text:{messages:[{selector:"@a"},"","",""]}}')
    m = said_one(a, "data get block 4 -60 4 front_text.messages[0]")
    assert "Alice" in str(m["with"][-1]) and "Bob" in str(m["with"][-1]), m


@test()
def engine_a_function_that_never_ends_is_ended(srv: Server):
    """max_command_sequence_length: so many commands, stages and calls, and all of the run is over with nobody told; the server goes on."""
    a = _engine_functions(srv, {"ever": [ENGINE_ADDS + "1", "function e:ever"], "grows": ["execute as @e[tag=three] run function e:grows", ENGINE_ADDS + "1"], "ten": [ENGINE_ADDS + "1"] * 10})
    for limit, n in ((10, 5), (1001, 500)):     # (the call that is typed is none of them: FunctionCommand queues it)
        run_command(a, f"gamerule minecraft:max_command_sequence_length {limit}")
        got = _engine_calls(a, "function e:ever", "#n")[1]
        assert abs(got - n) <= 1, (limit, got)
    assert _engine_calls(a, "function e:grows", "#n")[1] is None
    run_command(a, "gamerule minecraft:max_command_sequence_length 65536")
    assert _engine_calls(a, "function e:ever", "#n")[1] > 30_000 and _engine_calls(a, "function e:ten", "#n")[1] == 10
    assert srv.stop() == 0


@test()
def engine_who_is_gone_is_still_who_runs_the_rest(srv: Server):
    """EntitySelector: "@s" is whom the source has in its hand, and whether that one is still in a level is not asked. So a function that kills its own marker goes
    on from where it stood, with its name, its tags and its score; and of three that a line is run for, each has its turn though the first has killed them all."""
    a = _engine_functions(srv, {
        "ends": ["tag @s add dying", "kill @s", "execute at @s run setblock ~ ~3 ~ gold_block", "execute as @s at @s if entity @s[tag=dying,type=marker,distance=..1] run " + ENGINE_ADDS + "1",
                 "execute if entity @s[tag=none] run " + ENGINE_ADDS + "100", "execute if entity @e[tag=dying] run " + ENGINE_ADDS + "100", "scoreboard players add @s n 5",
                 "execute store result score #s n run scoreboard players get @s n", "execute as @s run say I was @s", 'tellraw @a {"selector":"@s"}', "execute positioned as @s run tp @e[tag=stays] ~ ~ ~"],
        "reaps": ["kill @e[tag=three]", "execute at @s if entity @s[type=marker] run " + ENGINE_ADDS + "1"]})
    run_command(a, 'summon marker 9 -60 9 {Tags:["stays"]}')
    mark = len(a.chat)
    n, stored = _engine_calls(a, "execute as @e[tag=n1] at @s run function e:ends", "#n", "#s")[1:]
    assert (n, stored) == (1, 5), (n, stored)
    assert said_one(a, "execute if block 2 -57 2 gold_block") == tr(ENGINE_PASS)
    heard = a.chat[mark:]
    (said,) = [m[1]["message"] for m in heard if m[0] == "disguised"]
    assert "I was " in str(said) and "entity.minecraft.marker" in str(said), said       # (whom it names; who says it stands beside it)
    assert [m[1].get("translate") for m in heard if m[0] == "system" and isinstance(m[1], dict) and "insertion" in m[1]] == ["entity.minecraft.marker"], heard
    assert said_one(a, "execute if entity @e[tag=stays,x=2.5,y=-60,z=2.5,distance=..0.1]") == tr(ENGINE_PASS + "_count", 1)
    assert said_one(a, "execute if entity @e[tag=three]") == tr(ENGINE_PASS + "_count", 2)
    run_command(a, 'summon marker 2 -60 2 {Tags:["three"]}')
    assert _engine_calls(a, "execute as @e[tag=three] run function e:reaps", "#n")[1] == 3
    assert said_one(a, "execute if entity @e[tag=three]") == failure(tr(ENGINE_FAIL))


@test()
def engine_a_line_has_one_purse_for_all_it_asks(srv: Server):
    """What a line may ask of the packs' conditions is one thing for all of its stages, its command and its sources (server/items/loot_context.hpp: LootWork). A predicate that costs more
    than half of it is asked once: of a second source it is not, nor by the command behind the stage that has asked it. Nothing is done for whom it was not asked, and that is said once.
    The next line has as much again, in a function as well, and one that a function comes into the middle of goes on with what it had left. What is only being typed has less."""
    draws = {"type": "minecraft:int_value_check", "value": {"type": "minecraft:binomial", "n": 60000, "p": 0.5}, "test": {"min": 0}}
    dear, mine = "if predicate e:dear ", "scoreboard players add @s[predicate=e:dear] n 1"
    a = _engine_functions(srv, {"predicate/dear.json": json.dumps({"type": "minecraft:all_of", "terms": [draws] * 5}), "predicate/cheap.json": json.dumps({"type": "minecraft:random_chance", "chance": 2.0}),
                                "twice": [f"execute {dear}run {ENGINE_ADDS}1"] * 2 + ["return 1"], "each": ["execute as @e[tag=three] run " + mine]})

    def asked(line: str) -> tuple:
        """How often it was refused, what else was said, the score of `#n`, and how many of the three have one."""
        said, n = _engine_calls(a, line, "#n")
        refused = [m for m in said if "That is more to draw than one command may here" in str(m)]
        have = said_one(a, "execute if entity @e[tag=three,scores={n=1}]")
        run_command(a, "scoreboard players reset @e[tag=three] n")
        return len(refused), len(said) - len(refused), n, have["with"][0] if "with" in have else 0

    one, three = "execute as @e[tag=n0] ", "execute as @e[tag=three] "
    for line, expected in (
            (one + dear + "run " + ENGINE_ADDS + "1", (0, 1, 1, 0)),
            (one + "run " + mine, (0, 1, None, 1)),
            # ---- of all its sources: in a stage, by a command, where a condition is all there is
            (three + dear + "run " + ENGINE_ADDS + "1", (1, 0, None, 0)),
            (three + "unless predicate e:dear run " + ENGINE_ADDS + "1", (1, 0, None, 0)),
            (three + "run " + mine, (1, 1, None, 1)),
            (three + "unless predicate e:dear", (1, 0, None, 0)),
            # ---- of a stage and what stands behind it
            (one + dear + "run " + mine, (1, 0, None, 0)),
            (one + dear + dear + "run " + ENGINE_ADDS + "1", (1, 0, None, 0)),
            # ---- each line of a function has its own, and takes nothing of the one it stands in
            (one + "run function e:twice", (0, 2, 2, 0)),       # ("Running function", and what it returned)
            (one + "if function e:twice " + dear + "run " + ENGINE_ADDS + "10", (0, 1, 12, 0)),
            (one + dear + "if function e:twice " + dear + "run " + ENGINE_ADDS + "10", (1, 0, 2, 0)),
            ("function e:each", (0, 1, None, 1))):
        got = asked(line)
        assert got == expected, (line, got)
    # The tags of whom a selector names are offered while the line is typed, and it is asked of each with every letter.
    assert {"three", "n0", "n1", "n2"} <= set(suggestions(a, "/tag @e[predicate=e:cheap] remove ")[2])
    assert suggestions(a, "/tag @e[predicate=e:dear] remove ")[2] == []


@test()
def engine_what_is_wrong_is_said_behind_its_callback(srv: Server):
    """ContextChain.runExecutable tells the callback of a command that failed and throws then. So a bar that such a line stores into has moved before the red words come,
    and where the callback itself throws - a health objective takes no value - those are never said."""
    a = _packs_op(srv)
    for line in ("scoreboard objectives add n dummy", "scoreboard objectives add h health", 'bossbar add e:bar "bar"', "bossbar set e:bar value 50", "bossbar set e:bar players @s"):
        run_command(a, line)
    a.order = []
    (said,) = run_command(a, "execute store success bossbar e:bar value run scoreboard players get #none n")["said"]
    told, a.order = [name for name in a.order if name in ("boss_event", "system_chat")], None
    assert said == failure(tr("commands.scoreboard.players.get.null", "n", "#none")), said
    assert told == ["boss_event", "system_chat"], told
    (said,) = run_command(a, "execute store result score @s h run scoreboard players get #none n")["said"]
    assert "command.failed" in str(said) and "commands.scoreboard.players.get.null" not in str(said), said


@test()
def engine_every_dimension_is_asked_for_all_sources_at_once(srv: Server):
    """A stage for eighty sources in two dimensions: everybody of either by everybody, one of all at random for each, the nearest two of each; more than the
    rule allows is nothing; and who is only looked for is found wherever they are."""
    a, b = _engine_start(srv)
    run_command(a, "scoreboard objectives add n dummy")
    for x in range(40):
        a.send("chat_command", mc.mc_str(f'summon marker {x % 8} -60 {x // 8} {{Tags:["many","here"]}}'))
        a.send("chat_command", mc.mc_str(ENGINE_THERE + f'summon marker {x % 8} 70 {x // 8} {{Tags:["many","there"]}}'))
        if x % 8 == 7:
            settle(a)
    told_by(a), a.mark_chat_read()
    count = lambda line: _engine_calls(a, f"{line} run scoreboard players add #n n 1", "#n")[1]  # noqa: E731
    assert count("execute as @e[tag=many]") == 80
    assert count("execute as @e[tag=many] at @e[tag=many]") == 6400
    assert count("execute as @e[tag=many] at @s positioned ~ ~ ~ as @e[tag=many,sort=random,limit=1]") == 80
    assert count("execute as @e[tag=many] at @s as @e[tag=many,sort=nearest,limit=2]") == 160
    assert count("execute as @e[tag=many] at @s as @e[tag=many,distance=..0.1]") == 80
    assert count("execute as @e[tag=many] at @s if entity @e[tag=here,distance=..100]") == 40
    assert count("execute as @e[tag=many] at @s if entity @e[tag=there]") == 80
    assert count("execute as @e[tag=many] unless entity @e[tag=nowhere]") == 80
    # One of all of them, whoever it is: over so many draws each half has its share.
    assert 5 < count("execute as @e[tag=many] as @e[tag=many,sort=random,limit=1] if entity @s[tag=here]") < 75
    run_command(a, "gamerule minecraft:max_command_forks 1000")
    assert count("execute as @e[tag=many] at @e[tag=many]") is None and count("execute as @e[tag=many]") == 80


@test()
def engine_everybody_is_counted_with_every_tick(srv: Server):
    """`scoreboard players add @a n 1` in a function that ticks: who plays in another dimension is counted, and who is between two just then - no tick is missed by
    anybody. (And no dimension stands still for it: what is asked of them is on the list of who is online.)"""
    a, b = _engine_start(srv)
    run_command(a, "scoreboard objectives add n dummy")
    _packs_write(srv.world, "engine", {"minecraft/tags/function/tick.json": ["e:tick"], "e/function/zero.mcfunction": ["scoreboard players set @a n 0", "scoreboard players set #ticks n 0"],
                                       "e/function/tick.mcfunction": ["scoreboard players add @a n 1", "scoreboard players add #ticks n 1"],
                                       "e/function/same.mcfunction": ["execute if score Alice n = #ticks n if score Bob n = #ticks n run return 1", "return 0"]})
    _packs_ask(a, "reload", "datapack list available", answers=2)
    run_command(a, "function e:zero")
    for where in ("overworld", "the_nether", "overworld", "the_nether"):
        b.order = []
        b.send("chat_command", mc.mc_str(f"execute in minecraft:{where} run tp Bob 4.5 {-60 if where == 'overworld' else 70} 4.5"))
        crossed(b, said=False)
        b.send("player_loaded")
        hears(3, a, b)
    a.mark_chat_read()
    assert run_command(a, "function e:same")["said"][-1] == tr("commands.function.result", "e:same", 1), [said_one(a, f"scoreboard players get {who} n") for who in ("Alice", "Bob", "#ticks")]


@test()
def engine_who_runs_a_line_may_go_while_it_waits(srv: Server):
    """A run waits for the floor in its middle, and another one's is done in its dimension meanwhile: who runs it may be killed there, or sent elsewhere. Each has its
    turn all the same, from where it stood."""
    a, b = _engine_start(srv)
    run_command(a, "scoreboard objectives add n dummy")
    # (What is before the first line that needs the nether asks for nobody else: `distance` is of this level alone.)
    _packs_write(srv.world, "engine", {
        "e/function/works.mcfunction": ["scoreboard players set #n n 0", "execute store result score #m n if entity @e[tag=w,distance=..200]", "execute as @e[tag=w,distance=..200] run function e:each",
                                        "execute if score #n n = #m n run return 1", "return 0"],
        "e/function/each.mcfunction": [ENGINE_THERE + "setblock 12 72 12 stone", ENGINE_THERE + "setblock 12 72 12 air", "execute at @s if block ~ ~-1 ~ grass_block run scoreboard players add #n n 1"]})
    _packs_ask(a, "reload", "datapack list available", answers=2)
    over = "execute in minecraft:overworld "
    for turn in range(25):
        for n in range(4):
            assert _engine_at_once(a, f'summon marker {n} -60 {turn % 8} {{Tags:["w"]}}')[0]["translate"] == "commands.summon.success"
        mark = len(a.chat)
        gone = "run kill @e[tag=w]" if turn % 2 else "as @e[tag=w] in minecraft:the_nether run tp @s ~ ~ ~"
        b.send("chat_command", mc.mc_str(over + gone))
        a.send("chat_command", mc.mc_str("function e:works"))
        pass_ticks((a, b), lambda _: any(m.get("translate") == "commands.function.result" for m in a.said(mark)))
        (came,) = [m["with"][1] for m in a.said(mark) if m.get("translate") == "commands.function.result"]
        assert came == 1, (turn, came)
        hears(1, a, b)
        _engine_at_once(a, "kill @e[tag=w]"), a.mark_chat_read()


@test()
def engine_a_run_is_not_waited_for_when_the_server_stops(srv: Server):
    """`max_command_sequence_length` as high as it goes, and a function that calls itself: no game comes to the end of its loop, where it would read that the server
    stops. The run looks for itself, and the log says what was not carried out - and so does who typed it read, ahead of being put out."""
    a = _engine_functions(srv, {"begins": ["say it begins", "function e:ever"], "ever": [ENGINE_ADDS + "1", "function e:ever"]})
    run_command(a, "gamerule minecraft:max_command_sequence_length 2147483647")
    since, mark = len(srv.read_log()), len(a.chat)
    a.send("chat_command", mc.mc_str("function e:begins"))
    srv.wait_log("it begins", since=since)
    assert srv.stop() == 0
    assert "the server stops, and this is not carried out to its end: e:ever" in srv.read_log()[since:]
    try:
        while a.recv():
            pass
    except ConnectionError:
        pass
    assert "The server stops, and this is not carried out to its end" in str(a.chat[mark:]), a.chat[mark:]
