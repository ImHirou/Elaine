# SPDX-License-Identifier: GPL-3.0-or-later
# What a command puts on a client's screen: /title, /particle, /posteffect, /dialog (docs/conventions/commands.md, "What a command
# shows"). What a vanilla server makes of the same, and of every mistake, is compared by tools/vanilla/record_steps/show.py.


def _show_start(srv: Server, *names: str) -> list:
    """They are in, and stand where everybody begins; the first of them is an operator."""
    clients = []
    for name in names:
        c = srv.client()
        join(c, name)
        clients.append(c)
    if len(clients) > 1:
        clients[0].expect("player_info_update")
    for c in clients:
        c.send("player_loaded")
    settle(*clients)
    make_op(srv, clients[0], names[0])
    return clients


def _show_says(a: Client, line: str, *others: Client) -> list:
    """What the operator is answered, however long it takes: somebody the line names may be in another dimension."""
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str(line))
    pass_ticks((a, *others), lambda _: a.said(mark))
    return a.said(mark)


def _show_words(v) -> str:
    """Component.getString of literal text."""
    return v if isinstance(v, str) else str(v.get("text", "")) + "".join(_show_words(x) for x in v.get("extra", []))


def _show_sent_to_the_nether(a: Client, b: Client) -> None:
    """Bob is at 8.5 70 8.5 there, and has seen the chunks of it."""
    b.order = []
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
    crossed(b, said=False)
    b.send("player_loaded")
    pass_ticks((a, b), lambda _: a.said())
    a.mark_chat_read()


@test()
def show_titles(srv: Server):
    """/title, each way of writing it: what its targets are sent, and nobody else is; how one is named and how several are counted; a text
    that asks for a score has that of whoever reads it; and who is no operator has no such command."""
    a, b = _show_start(srv, "Alice", "Bob")
    bob = player_name("Bob")
    assert said_one(a, 'title Bob title {text:"Hi",color:"red"}') == tr("commands.title.show.title.single", bob)
    assert said_one(a, 'title Bob subtitle ["under"]') == tr("commands.title.show.subtitle.single", bob)
    assert said_one(a, 'title Bob actionbar "over"') == tr("commands.title.show.actionbar.single", bob)
    assert said_one(a, "title Bob times 1s 2 0") == tr("commands.title.times.single", bob)
    settle(b)
    red = {"text": "Hi", "color": "red"}
    assert b.title_log == [("set_title_text", red), ("set_subtitle_text", "under"), ("set_action_bar_text", "over"),
                           ("set_titles_animation", (20, 2, 0))], b.title_log
    assert (b.title, b.subtitle, b.action_bar, b.title_times) == (red, "under", "over", (20, 2, 0))
    assert a.title_log == [], a.title_log
    assert said_one(a, "title Bob clear") == tr("commands.title.cleared.single", bob)
    settle(b)
    assert (b.title, b.subtitle, b.title_times) == (None, None, (20, 2, 0)), b.title_log
    assert said_one(a, "title @a reset") == tr("commands.title.reset.multiple", 2)
    settle(b)
    assert a.title_log == [("clear_titles", True)] and b.title_log[-2:] == [("clear_titles", False), ("clear_titles", True)], b.title_log
    assert b.title_times == (10, 70, 20)
    # A score of whoever reads it.
    run_command(a, "scoreboard objectives add o dummy")
    run_command(a, "scoreboard players set Alice o 5")
    run_command(a, "scoreboard players set Bob o 7")
    assert said_one(a, 'title @a title {text:"You have ",extra:[{score:{name:"*",objective:"o"}}]}') == tr("commands.title.show.title.multiple", 2)
    settle(b)
    assert (a.title, b.title) == ({"text": "You have ", "extra": ["5"]}, {"text": "You have ", "extra": ["7"]}), (a.title, b.title)
    # ---- what is none of them
    was = len(a.title_log), len(b.title_log)
    assert said_one(a, 'title Nobody title "x"') == failure(tr("argument.entity.notfound.player"))
    line = "title Bob title {translate:3}"
    said = run_command(a, line)["said"]
    assert len(said) == 2 and said[0]["extra"][0]["translate"] == "argument.component.invalid" and said[1] == here(line, 16), said
    assert run_command(a, "title Bob times 1 2")["said"][0] == failure(tr("command.unknown.command"))
    assert run_command(a, "title Bob times 1 -2 3")["said"][0]["extra"][0]["translate"] == "argument.time.tick_count_too_low"
    line = 'title Alice title "x"'
    assert run_command(b, line)["said"] == [failure(tr("command.unknown.command")), here(line, 0)]
    assert (len(a.title_log), len(b.title_log)) == was, (a.title_log, b.title_log)


@test()
def show_a_title_to_somebody_in_another_dimension(srv: Server):
    """A title, a post effect and a dialog for everybody, of whom one is in the nether: each has it, and one sentence speaks of both - or of
    the one that anything was changed of, by his name."""
    a, b = _show_start(srv, "Alice", "Bob")
    _show_sent_to_the_nether(a, b)
    assert _show_says(a, 'title @a title "All"', b) == [tr("commands.title.show.title.multiple", 2)]
    pass_ticks((a, b), lambda _: b.title == "All")
    assert a.title == "All"
    assert _show_says(a, 'title Bob subtitle "One"', b) == [tr("commands.title.show.subtitle.single", player_name("Bob"))]
    pass_ticks((a, b), lambda _: b.subtitle == "One")
    assert a.subtitle is None
    assert _show_says(a, "posteffect add @s creeper") == [tr("commands.posteffect.add.success.single", "minecraft:creeper", player_name("Alice"))]
    assert _show_says(a, "posteffect add @a creeper", b) == [tr("commands.posteffect.add.success.single", "minecraft:creeper", player_name("Bob"))]
    pass_ticks((a, b), lambda _: b.post_effects == ["minecraft:creeper"])
    assert _show_says(a, "posteffect list Bob", b) == [tr("commands.posteffect.list.success", player_name("Bob"), 1, "minecraft:creeper")]
    assert _show_says(a, "posteffect clear @a", b) == [tr("commands.posteffect.clear.success.multiple", 2)]
    assert _show_says(a, "posteffect clear @a", b) == [failure(tr("commands.posteffect.clear.failed"))]
    pass_ticks((a, b), lambda _: a.post_effects == b.post_effects == [])
    assert _show_says(a, "dialog show @a server_links", b) == [tr("commands.dialog.show.multiple", 2)]
    pass_ticks((a, b), lambda _: a.dialog == b.dialog == "minecraft:server_links")
    assert _show_says(a, "dialog clear Bob", b) == [tr("commands.dialog.clear.single", player_name("Bob"))]
    pass_ticks((a, b), lambda _: b.dialog is None)
    assert a.dialog == "minecraft:server_links"


@test()
def show_particles(srv: Server):
    """/particle: where they are (a whole number is the middle of a block; a spread is not), how many, how fast, with the options of their
    type; to whoever is within thirty-two blocks, by `force` within five hundred and twelve; to those that are named, of whom one is
    too far off; and what it says when nobody has seen any."""
    a, b = _show_start(srv, "Alice", "Bob")
    b.go(SPAWN[0] + 7.0, SPAWN[1], SPAWN[2])
    settle(a, b)
    flame, shown = mc.PARTICLE_NAMES.index("minecraft:flame"), tr("commands.particle.success", "minecraft:flame")
    f = lambda v: struct.unpack(">f", struct.pack(">f", v))[0]      # noqa: E731
    assert said_one(a, "particle flame") == shown
    settle(b)
    assert a.particles == b.particles == [(flame, SPAWN, (0.0, 0.0, 0.0), (0.0, 0.0, 0.0), 0)], (a.particles, b.particles)
    assert said_one(a, "particle flame 8 -58 9 1 0.5 2 0.1 30") == shown
    settle(b)
    assert b.particles[1:] == [(flame, (8.5, -58.0, 9.5), (1.0, 0.5, 2.0), (f(0.1),) * 3, 30)], b.particles
    assert b.particle_options == [("minecraft:flame", (), False, False)] * 2, b.particle_options
    assert said_one(a, "particle dust{color:[1.0,0.0,0.0],scale:2} ~ ~1 ~ 0 0 0 0 1 force @a") == tr("commands.particle.success", "minecraft:dust")
    assert said_one(a, 'particle minecraft:item{item:{id:"stone",count:2}} ~ ~1 ~ 0 0 0 0 1 normal Bob') == tr("commands.particle.success", "minecraft:item")
    settle(b)
    red = struct.unpack(">i", b"\xff\xff\x00\x00")[0]
    assert b.particle_options[2:] == [("minecraft:dust", (red, 2.0), True, False), ("minecraft:item", (I["kStone"], 2, {}), False, False)], b.particle_options
    assert a.particle_options[2:] == [("minecraft:dust", (red, 2.0), True, False)], a.particle_options
    # ---- thirty-two blocks: from the middle of the block that somebody stands in. Alice is 31 from there, Bob 38.
    marks = len(a.particles), len(b.particles)
    east = SPAWN[0] - 31.0
    assert said_one(a, f"particle flame {east} {SPAWN[1] + 0.5} {SPAWN[2]} 0 0 0 0 1") == shown
    settle(b)
    assert (len(a.particles), len(b.particles)) == (marks[0] + 1, marks[1]), "he is too far off"
    assert said_one(a, f"particle flame {east} {SPAWN[1] + 0.5} {SPAWN[2]} 0 0 0 0 1 normal Bob") == failure(tr("commands.particle.failed"))
    assert said_one(a, f"particle flame {east} {SPAWN[1] + 0.5} {SPAWN[2]} 0 0 0 0 1 force") == shown
    settle(b)
    assert (len(a.particles), len(b.particles)) == (marks[0] + 2, marks[1] + 1), "but not for that"
    assert said_one(a, f"particle flame {SPAWN[0] + 600} -60 8 0 0 0 0 1 force") == failure(tr("commands.particle.failed"))
    # ---- what is none
    assert said_one(a, "particle dust")["extra"][0]["translate"] == "particle.invalidOptions"
    line = "particle nothing"
    assert run_command(a, line)["said"] == [failure(tr("particle.notFound", "minecraft:nothing")), here(line, len(line))]
    assert said_one(a, "particle flame 0 0 0 0 0 0 0 1 force Nobody") == failure(tr("argument.entity.notfound.player"))
    assert run_command(a, "particle flame ~ ~ ~ 1 1 1")["said"][0] == failure(tr("command.unknown.command"))
    assert run_command(a, "particle flame ~ ~ ~ 1 1 1 -1 1")["said"][0] == failure(tr("argument.float.low", 0.0, -1.0))


@test()
def show_particles_in_the_level_of_the_line(srv: Server):
    """Particles are of one level: Bob, in the nether, sees none of the overworld's though he is named, stands at the very place, and
    `force` is said; and those of a line that is run in the nether he sees, and Alice does not."""
    a, b = _show_start(srv, "Alice", "Bob")
    _show_sent_to_the_nether(a, b)
    marks = len(a.particles), len(b.particles)
    assert _show_says(a, "particle flame 8.5 70 8.5 0 0 0 0 1 force Bob", b) == [failure(tr("commands.particle.failed"))]
    assert _show_says(a, "particle flame 8.5 -58 8.5 0 0 0 0 1 force @a", b) == [tr("commands.particle.success", "minecraft:flame")]
    assert (len(a.particles), len(b.particles)) == (marks[0] + 1, marks[1]), (a.particles, b.particles)
    assert _show_says(a, "execute in minecraft:the_nether run particle flame 8.5 70 8.5 0 0 0 0 1", b) == [tr("commands.particle.success", "minecraft:flame")]
    pass_ticks((a, b), lambda _: len(b.particles) == marks[1] + 1)
    assert len(a.particles) == marks[0] + 1, a.particles


@test()
def show_post_effects_stay_with_their_player():
    """/posteffect: a list of names without doubles, told whole with the tick it was changed in and once however often that was; told as well
    to who joins, comes back from death or is in another level, though it be empty; and kept in the player's file."""
    world = tempfile.mkdtemp(prefix="world-shaders-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        a, b = _show_start(srv, "Alice", "Bob")
        bob = player_name("Bob")
        assert a.post_effect_log == b.post_effect_log == [[]], (a.post_effect_log, b.post_effect_log)
        assert said_one(a, "posteffect list Bob") == tr("commands.posteffect.list.empty", bob)
        assert said_one(a, "posteffect remove Bob invert") == failure(tr("commands.posteffect.remove.failed"))
        assert said_one(a, "posteffect clear Bob") == failure(tr("commands.posteffect.clear.failed"))
        settle(b)
        assert b.post_effect_log == [[]], b.post_effect_log
        # Two changes in one tick - a command block and the one it leads to: he is told once, of both.
        told = len(b.post_effect_log)
        x, y, z = int(SPAWN[0]) - 4, int(SPAWN[1]), int(SPAWN[2]) + 4
        run_command(a, f'setblock {x} {y} {z} command_block[facing=east]{{Command:"posteffect add Bob one"}}')
        run_command(a, f'setblock {x + 1} {y} {z} chain_command_block[facing=east]{{auto:1b,Command:"posteffect add Bob two"}}')
        run_command(a, f"setblock {x} {y} {z + 1} redstone_block", ticks=6)
        hears(4, b)                 # (he stands by, and sees the blocks that she puts there)
        assert b.post_effect_log[told:] == [["minecraft:one", "minecraft:two"]], b.post_effect_log
        run_command(a, "posteffect clear Bob")
        a.mark_chat_read()
        # (Two lines that she writes together: read in one loop, or in two.)
        settle(b)
        told = len(b.post_effect_log)
        mark = len(a.chat)
        a.send_together(("chat_command", mc.mc_str("posteffect add Bob invert")), ("chat_command", mc.mc_str("posteffect add @a a:b/c")))
        settle(a, b)
        assert a.said(mark) == [tr("commands.posteffect.add.success.single", "minecraft:invert", bob),
                                tr("commands.posteffect.add.success.multiple", "a:b/c", 2)], a.said(mark)
        both = ["minecraft:invert", "a:b/c"]
        assert b.post_effect_log[-1] == both and a.post_effects == ["a:b/c"], (a.post_effect_log, b.post_effect_log)
        assert b.post_effect_log[told:] in ([both], [both[:1], both]), b.post_effect_log
        assert said_one(a, "posteffect add Bob minecraft:invert") == failure(tr("commands.posteffect.add.failed"))
        assert said_one(a, "posteffect list Bob") == tr("commands.posteffect.list.success", bob, 2, "minecraft:invert, a:b/c")
        assert run_command(a, "posteffect list @a")["said"][0] == failure(tr("argument.player.toomany"))
        saved = said_one(a, "data get entity Bob post_effects")
        assert saved["translate"] == "commands.data.entity.query" and _show_words(saved["with"][-1]) == '["minecraft:invert", "a:b/c"]', saved
        # ---- another level, and back from death there
        told = len(b.post_effect_log)
        _show_sent_to_the_nether(a, b)
        assert b.post_effect_log[told:] == [both], b.post_effect_log
        told = len(b.post_effect_log)
        assert _show_says(a, "kill Bob", b)
        pass_ticks((a, b), lambda _: b.death_message is not None)
        b.send("client_command", varint(0))
        pass_ticks((a, b), lambda got: any(c is b and name == "game_event" for c, name, _ in got))
        assert b.post_effect_log[told:] == [both], b.post_effect_log
        # ---- taken away: the first is, the other stays
        a.mark_chat_read()
        assert _show_says(a, "posteffect remove Bob invert", b)[-1] == tr("commands.posteffect.remove.success.single", "minecraft:invert", bob)
        pass_ticks((a, b), lambda _: b.post_effects == ["a:b/c"])
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)

        srv = Server(EXE, world=world)
        a, b = _show_start(srv, "Alice", "Bob")
        assert a.post_effect_log == b.post_effect_log == [["a:b/c"]], (a.post_effect_log, b.post_effect_log)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def show_dialogs(srv: Server):
    """/dialog: one of the registry by its name, one that is written out - told as vanilla would write it, without what is as it is by
    default -, none any more; and what is no dialog. A sign that may opens one as well."""
    a, b = _show_start(srv, "Alice", "Bob")
    bob = player_name("Bob")
    assert said_one(a, "dialog show Bob quick_actions") == tr("commands.dialog.show.single", bob)
    assert said_one(a, 'dialog show Bob {type:"notice",title:{text:"Hi"},pause:true,body:[{type:"plain_message",contents:"Hello"}],'
                       'action:{label:"Go",width:150,action:{type:"run_command",command:"/list"}}}') == tr("commands.dialog.show.single", bob)
    assert said_one(a, "dialog clear @a") == tr("commands.dialog.clear.multiple", 2)
    settle(b)
    written = {"action": {"action": {"type": "minecraft:run_command", "command": "/list"}, "label": "Go"}, "title": "Hi",
               "body": {"contents": "Hello", "type": "minecraft:plain_message"}, "type": "minecraft:notice"}
    assert b.dialog_log == ["minecraft:quick_actions", written, None], b.dialog_log
    assert mc.nbt(b.dialog_log[1]) == mc.nbt(written), "in the order of vanilla's tag"
    assert a.dialog_log == [None], a.dialog_log
    line = "dialog show Bob nothing"
    assert run_command(a, line)["said"] == [failure(tr("argument.resource_or_id.no_such_element", "minecraft:nothing", "minecraft:dialog")), here(line, len(line))]
    line = "dialog show Bob {type:notice}"
    said = run_command(a, line)["said"]
    assert said[0]["extra"][0]["translate"] == "argument.resource_or_id.failed_to_parse" and said[1] == here(line, len(line)), said
    assert said_one(a, "dialog show Nobody quick_actions") == failure(tr("argument.entity.notfound.player"))
    settle(b)
    assert len(b.dialog_log) == 3, b.dialog_log
    # ---- a score in one stays a score: nobody resolves a dialog's texts.
    run_command(a, "scoreboard objectives add o dummy")
    run_command(a, "scoreboard players set Bob o 7")
    said_one(a, 'dialog show Bob {type:notice,title:{score:{name:"*",objective:"o"}}}')
    settle(b)
    assert b.dialog == {"title": {"score": {"name": "*", "objective": "o"}}, "type": "minecraft:notice"}, b.dialog
    # ---- a text that opens one, and a sign: the one is the client's to click, the other the server's.
    shown = {"text": "x", "click_event": {"dialog": "minecraft:server_links", "action": "show_dialog"}}
    run_command(a, 'tellraw @s {text:"x",click_event:{action:"show_dialog",dialog:"server_links"}}')
    assert a.said()[-1] == shown, a.said()[-1]
    pos = (int(SPAWN[0]), int(SPAWN[1]), int(SPAWN[2]) + 2)
    for may, opened in ((1, ["minecraft:server_links"]), (0, [])):
        mark = len(a.dialog_log)
        run_command(a, "setblock %d %d %d air" % pos)
        run_command(a, "setblock %d %d %d oak_sign[rotation=8]{is_waxed:1b,allow_op_features:%db,front_text:{messages:["
                       '{text:"x",click_event:{action:"show_dialog",dialog:"server_links"}},"","",""]}}' % (*pos, may))
        click(a, pos, 2, seq=2 - may)
        collect(a)
        assert a.dialog_log[mark:] == opened, (may, a.dialog_log)


@test()
def show_a_sign_that_tells_the_server_something(srv: Server):
    """A sign's click event of the type `custom` comes to nothing (MinecraftServer.handleCustomClickAction writes a line of the debug log)
    and takes the click; what stands on the lines behind it is done all the same."""
    a, = _show_start(srv, "Alice")
    pos = (int(SPAWN[0]), int(SPAWN[1]), int(SPAWN[2]) + 2)
    custom = '{text:"x",click_event:{action:"custom",id:"a:b",payload:{a:1b}}}'
    run = '{text:"y",click_event:{action:"run_command",command:"title @s actionbar \\"done\\""}}'
    for seq, (lines, title) in enumerate(((f'{custom},"","",""', None), (f'{custom},{run},"",""', "done")), 1):
        run_command(a, "setblock %d %d %d air" % pos)
        run_command(a, "setblock %d %d %d oak_sign[rotation=8]{is_waxed:1b,allow_op_features:1b,front_text:{messages:[%s]}}" % (*pos, lines))
        mark = len(a.dialog_log)
        click(a, pos, 2, seq=seq)
        collect(a)
        assert a.action_bar == title and a.dialog_log[mark:] == [], (lines, a.action_bar, a.dialog_log)


@test()
def show_no_more_than_a_client_can_take(srv: Server):
    """What vanilla puts no end to and a client cannot live with is refused, and nobody is sent anything: particles without number, a
    dialog of two thousand million columns; so is a title that fits no frame, and one post effect too many. A name whose click has an
    identifier that is too long with its namespace is a stack that everybody can read, with none."""
    a, b = _show_start(srv, "Alice", "Bob")
    marks = len(b.particles), len(b.dialog_log), len(b.title_log)
    assert said_one(a, "particle flame ~ ~ ~ 0 0 0 0 65536") == tr("commands.particle.success", "minecraft:flame")
    for what, count in (("flame", 65537), ("flame", 2147483647), ("geyser{water_blocks:4}", 10923), ("geyser{water_blocks:64}", 1000)):
        said = said_one(a, f"particle {what} ~ ~ ~ 0 0 0 0 {count}")
        assert said == failure("Those are more particles than this server has a client make"), said
    assert said_one(a, "particle geyser{water_blocks:4} ~ ~ ~ 0 0 0 0 10") == tr("commands.particle.success", "minecraft:geyser")
    said = run_command(a, "dialog show Bob {type:multi_action,title:T,actions:[{label:A}],columns:2147483647}")["said"]
    assert said[0]["extra"][0]["translate"] == "argument.resource_or_id.failed_to_parse", said
    # Nine megabytes of a title: three hundred scores, each shown as thirty thousand letters.
    run_command(a, "scoreboard objectives add o dummy")
    run_command(a, "scoreboard players set Bob o 7")
    run_command(a, 'scoreboard objectives modify o numberformat fixed "' + "x" * 30000 + '"')
    score = '{score:{name:"*",objective:"o"}}'
    assert said_one(a, f'title Bob title ["",{",".join([score] * 300)}]') == failure("That text is too large to send")
    # Sixty-four kilobytes of names: two of thirty thousand letters, and no third.
    for letter, fits in (("a", True), ("b", True), ("c", False)):
        said = said_one(a, "posteffect add Bob " + letter * 32000)
        assert (said == failure(tr("commands.posteffect.add.failed"))) != fits, str(said)[:200]
    said = said_one(a, "posteffect list Bob")
    assert said["with"][1] == 2 and len(said["with"][2]) == 2 * 32010 + 2, str(said)[:200]
    settle(b)
    assert (len(b.particles), len(b.dialog_log), len(b.title_log)) == (marks[0] + 2, marks[1], marks[2])
    assert [len(e) for e in b.post_effects] == [32010, 32010]
    # ---- the name of a stack, as a creative client sends it
    name = {"text": "x", "click_event": {"action": "custom", "id": "a" * 65530}}
    a.send("set_creative_mode_slot", struct.pack(">h", 36) + mc.item_stack(I["kStone"], 1, {"kCustomName": mc.nbt(name)}))
    a.send("set_carried_item", struct.pack(">h", 0))
    settle(a, b)
    shown = {"text": "x", "click_event": {"action": "custom", "id": ""}}
    assert server_menu(a)[36][2]["kCustomName"] == shown, str(server_menu(a)[36])[:200]
    assert b.entities[a.entity_id].equipment[MAINHAND][2]["kCustomName"] == shown


@test()
def show_what_a_click_tells_the_server(srv: Server):
    """custom_click_action: what a dialog's button of that kind sends. With a tag or none it comes to nothing; one whose tag is none, or
    is nested deeper than sixteen, does not decode - in the configuration as in play."""
    a, = _show_start(srv, "Alice")
    fine = (mc.custom_click("a:b"), mc.custom_click("b", {"name": "Steve", "yes": mc.Byte(1)}), mc.custom_click("b", "text"))
    for body in fine:
        a.send("custom_click_action", body)
    settle(a)
    deep = 1
    for _ in range(17):
        deep = {"a": deep}
    broken = (mc.custom_click("A:b"), mc.mc_str("a:b") + b"\x00", mc.mc_str("a:b") + varint(3) + b"\x0a\x01\x00", mc.custom_click("a:b", deep),
              mc.custom_click("a:b") + b"\x00")
    for i, body in enumerate(broken):
        c = srv.client()
        join(c, f"Broken{i}")
        c.send("custom_click_action", body)
        assert c.expect("disconnect").nbt() == not_decoded("custom_click_action"), i
        c.expect_closed()
    c = srv.client()
    c.login("Early")
    c.send("custom_click_action", fine[1])
    c.send("custom_click_action", broken[3])
    for said in ("custom_payload", "update_enabled_features", "select_known_packs"):
        c.expect(said)
    assert c.expect("disconnect").nbt() == not_decoded("custom_click_action")
    c.expect_closed()


@test()
def show_the_tree_names_what_a_client_completes(srv: Server):
    """The commands packet: a particle and a dialog are argument types of their own, a post effect is an identifier that the client
    completes from the shaders it has (minecraft:post_effects); everything is a gamemaster's."""
    a, = _show_start(srv, "Alice")
    root = a.commands["children"]
    assert all(root[name]["restricted"] for name in ("title", "particle", "posteffect", "dialog"))
    name = root["particle"]["children"]["name"]
    assert name["parser"] == "kParticle" and name["executable"], name
    delta = name["children"]["pos"]["children"]["delta"]
    assert delta["parser"] == "kVec3" and not delta["executable"], delta
    count = delta["children"]["speed"]["children"]["count"]
    assert count["executable"] and list(count["children"]) == ["force", "normal"], count
    assert root["dialog"]["children"]["show"]["children"]["targets"]["children"]["dialog"]["parser"] == "kDialog"
    effect = root["posteffect"]["children"]["add"]["children"]["targets"]["children"]["posteffect"]
    assert (effect["parser"], effect["suggestions"]) == ("kResourceLocation", "minecraft:post_effects"), effect
    assert list(root["title"]["children"]["targets"]["children"]) == ["clear", "reset", "title", "subtitle", "actionbar", "times"]
