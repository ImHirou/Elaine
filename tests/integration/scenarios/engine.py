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


def _engine_at_once(c: Client, *lines: str) -> list:
    """What `c` is told of these lines before the answer to a ping that is written right behind them - which a server gives where it
    comes to it, in the middle of what it reads: so whatever is said of the lines by then was done when each of them was."""
    mark = len(c.chat)
    c.send_together(*(("chat_command", mc.mc_str(line)) for line in lines), ("ping_request", struct.pack(">q", 0xE2617E)))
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
    # ---- somebody who is elsewhere: done where he is, and said here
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
    # ---- who has only just come into a dimension that held nobody is found by the line behind the one that made him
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
    settle(a, b, c)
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
        settle(a, b, c)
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
