# SPDX-License-Identifier: GPL-3.0-or-later
# The locator bar and /waypoint (docs/conventions/waypoints.md; src/server/waypoints.cpp, src/server/locator.cpp,
# src/server/commands/waypoint.cpp). Which pair is of which kind, and when it gives way to another, is
# tests/unit/commands/waypoints_test.cpp's; here is who is told of whom at all. The same is asked of a vanilla server by
# tools/vanilla/record_steps/waypoints.py. What a client has of it is the test client's own (`Client.waypoints`, `waypoint_log`).

WAYPOINT_AT_SPAWN = ("block", (8, -60, 8))


def _waypoints_start(srv: Server, *names: str) -> tuple:
    """These join, each when the ones before it are there; the first is an operator. And what each join was answered with."""
    clients, joins = [], []
    for name in names:
        clients.append(srv.client())
        joins.append(join(clients[-1], name))
        clients[-1].send("player_loaded")
        for c in clients[:-1]:
            c.expect("player_info_update")
        settle(*clients)
    make_op(srv, clients[0], names[0])
    return tuple(clients), tuple(joins)


def _waypoints_news(c: Client, *names: str) -> list:
    """What it was told of them since this was asked last: (operation, whose, kind, at), and the colour or the style where there is one."""
    since, c.waypoints_read = getattr(c, "waypoints_read", 0), len(c.waypoint_log)
    who = {mc.offline_uuid(name): name for name in names}
    out = []
    for does, uuid, style, color, kind, at in c.waypoint_log[since:]:
        out.append((does, who.get(uuid, uuid), kind, at) + ((color,) if color is not None else ()) + ((style,) if style != "minecraft:default" else ()))
    return out


def _waypoints_quiet(*clients: Client) -> None:
    for c in clients:
        c.waypoints_read = len(c.waypoint_log)


def _waypoints_say(a: Client, line: str, *others: Client) -> dict:
    """The one answer to a line, wherever whom it names is."""
    (said,) = reaches(a, line, others)
    a.mark_chat_read()
    settle(a, *others)
    return said


def _waypoints_name(name: str, x: int, y: int, z: int, color: str = "#FFFFFF", dimension: str = "minecraft:overworld") -> dict:
    """WaypointCommand.listWaypoints: the name, which takes one there."""
    return player_name(name) | {"color": color, "hover_event": {"action": "show_text", "value": tr("chat.coordinates.tooltip")},
                                "click_event": {"action": "suggest_command", "command": f"/execute in {dimension} run tp @s {x} {y} {z}"}}


@test()
def waypoints_two_are_on_each_others_bars(srv: Server):
    """Who comes is told of who is there and the other way about, neither of itself; a step into the next block is an update, round a
    corner a new waypoint, within a block nothing; and who leaves is taken off it."""
    (a, b), _ = _waypoints_start(srv, "Alice", "Bob")
    kind, at = WAYPOINT_AT_SPAWN
    assert _waypoints_news(a, "Bob") == [("track", "Bob", kind, at)], a.waypoint_log
    assert _waypoints_news(b, "Alice") == [("track", "Alice", kind, at)], b.waypoint_log
    b.go(8.9, -60.0, 8.9)
    settle(a, b)
    assert _waypoints_news(a, "Bob") == []
    b.go(9.2, -60.0, 8.9)
    settle(a, b)
    assert _waypoints_news(a, "Bob") == [("update", "Bob", kind, (9, -60, 8))]
    b.go(10.2, -60.0, 9.2)
    settle(a, b)
    assert _waypoints_news(a, "Bob") == [("track", "Bob", kind, (10, -60, 9))]
    assert _waypoints_news(b, "Alice") == [], "who stands is no news to who walks"
    b.close()
    a.expect("player_info_remove")
    settle(a)
    assert _waypoints_news(a, "Bob") == [("untrack", "Bob", "empty", None)] and a.waypoints == {}


@test()
def waypoints_far_off_are_a_chunk_and_then_a_way(srv: Server):
    """Beyond the chunks of a view it is the chunk one is in, beyond 332 blocks which way it is - and of that nothing is said until it
    has turned by half a degree. What one knows of who stands still does not change with one's own way: it is another when that one goes
    two blocks at once, or is there anew (WaypointTransmitter.BlockConnection.isBroken asks where the source was, not who receives)."""
    (a, b), (_, jb) = _waypoints_start(srv, "Alice", "Bob")
    _waypoints_quiet(a, b)
    sent_to_chunk(srv, b, jb, "Bob", 56.5, -60.0, 8.5)
    settle(a, b)
    assert _waypoints_news(a, "Bob") == [("track", "Bob", "chunk", (3, 0))]
    assert _waypoints_news(b, "Alice") == [], "she has not moved: the block she is on is known"
    a.go(10.5, -60.0, 8.5)
    settle(a, b)
    assert _waypoints_news(b, "Alice") == [("track", "Alice", "chunk", (0, 0))]
    a.go(8.5, -60.0, 8.5)
    settle(a, b)
    sent_to_chunk(srv, b, jb, "Bob", 408.5, -60.0, 8.5)
    settle(a, b)
    assert _waypoints_news(b, "Alice") == [], "...nor her chunk"
    for hides in (INPUT_SHIFT, 0):
        a.send("player_input", bytes([hides]))
        settle(a, b)

    def told(c: Client, name: str, angle: float) -> None:
        news = _waypoints_news(c, name)
        assert news and news[-1][2] == "azimuth" and abs(news[-1][3] - angle) < 2e-5, (news, angle)
    told(a, "Bob", math.atan2(8.5 - 408.5, 0.0))
    told(b, "Alice", math.atan2(408.5 - 8.5, 0.0))
    b.go(408.5, -60.0, 11.5)
    settle(a, b)
    assert _waypoints_news(a, "Bob") == [] and _waypoints_news(b, "Alice") == [], "three blocks at four hundred are no half a degree"
    b.go(408.5, -60.0, 12.1)
    settle(a, b)
    assert a.waypoint_log[-1][0] == b.waypoint_log[-1][0] == "update"
    told(a, "Bob", math.atan2(-400.0, 12.1 - 8.5))
    told(b, "Alice", math.atan2(400.0, 8.5 - 12.1))


@test()
def waypoints_who_hides_is_on_nobodys_bar(srv: Server):
    """Who crouches, wears a pumpkin or is invisible is not transmitted, and is again when that is over; what each of the two ranges
    leaves out; and who watches is on the bar of who watches alone."""
    (a, b), _ = _waypoints_start(srv, "Alice", "Bob")
    kind, at = WAYPOINT_AT_SPAWN
    there, gone = [("track", "Bob", kind, at)], [("untrack", "Bob", "empty", None)]
    _waypoints_quiet(a, b)
    b.send("player_input", bytes([INPUT_SHIFT]))
    settle(a, b)
    assert _waypoints_news(a, "Bob") == gone
    b.send("player_input", bytes([0]))
    settle(a, b)
    assert _waypoints_news(a, "Bob") == there
    for on, off in (("item replace entity Bob armor.head with minecraft:carved_pumpkin", "item replace entity Bob armor.head with minecraft:air"),
                    ("effect give Bob minecraft:invisibility 60", "effect clear Bob minecraft:invisibility")):
        _waypoints_say(a, on, b)
        assert _waypoints_news(a, "Bob") == gone, on
        _waypoints_say(a, off, b)
        assert _waypoints_news(a, "Bob") == there, off
    assert _waypoints_news(b, "Alice") == [], "of who hides nothing changes for itself"

    # ---- a range is asked where somebody moves: five blocks away is out of five.
    _waypoints_say(a, "attribute Bob minecraft:waypoint_transmit_range base set 5", b)
    assert _waypoints_news(a, "Bob") == there, "it is made known anew where its range is written"
    b.go(13.5, -60.0, 8.5)
    settle(a, b)
    assert _waypoints_news(a, "Bob") == gone
    b.go(13.4, -60.0, 8.5)
    settle(a, b)
    assert _waypoints_news(a, "Bob") == [("track", "Bob", kind, (13, -60, 8))]
    _waypoints_say(a, "attribute Bob minecraft:waypoint_transmit_range base reset", b)
    _waypoints_quiet(a, b)
    # Who receives nobody (0) forgets all of them - and is, for that, nobody's waypoint either (ServerWaypointManager.removePlayer).
    _waypoints_say(a, "attribute Alice minecraft:waypoint_receive_range base set 0", b)
    assert _waypoints_news(a, "Bob") == gone and a.waypoints == {}
    assert _waypoints_news(b, "Alice") == [("untrack", "Alice", "empty", None)]
    b.go(12.4, -60.0, 8.5)
    settle(a, b)
    assert _waypoints_news(a, "Bob") == []
    _waypoints_say(a, "attribute Alice minecraft:waypoint_receive_range base reset", b)
    assert _waypoints_news(a, "Bob") == [("track", "Bob", kind, (12, -60, 8))]
    assert _waypoints_news(b, "Alice") == [("track", "Alice", kind, at)]

    # ---- spectators.
    _waypoints_say(a, "gamemode spectator Bob", b)
    b.go(12.4, -58.0, 8.5, False)
    settle(a, b)
    assert _waypoints_news(a, "Bob")[-1:] == gone, "with its next step"
    assert _waypoints_news(b, "Alice") == []
    _waypoints_say(a, "gamemode spectator Alice", b)
    a.go(8.5, -58.0, 8.5, False)
    settle(a, b)
    assert _waypoints_news(a, "Bob")[-1:] == [("track", "Bob", kind, (12, -58, 8))]


@test()
def waypoints_go_by_the_rule(srv: Server):
    """`locator_bar`: off, everybody is forgotten, and nothing is said of anybody; on again, everybody is there where they are by then."""
    (a, b), _ = _waypoints_start(srv, "Alice", "Bob")
    kind, at = WAYPOINT_AT_SPAWN
    _waypoints_quiet(a, b)
    assert said_one(a, "gamerule minecraft:locator_bar") == tr("commands.gamerule.query", "locator_bar", "true")
    assert said_one(a, "gamerule locator_bar false") == tr("commands.gamerule.set", "locator_bar", "false")
    settle(a, b)
    assert _waypoints_news(a, "Bob") == [("untrack", "Bob", "empty", None)] and _waypoints_news(b, "Alice") == [("untrack", "Alice", "empty", None)]
    b.go(9.5, -60.0, 8.5)
    b.send("player_input", bytes([INPUT_SHIFT]))
    settle(a, b)
    b.send("player_input", bytes([0]))
    settle(a, b)
    c = srv.client()
    join(c, "Carol")
    for other in (a, b):
        other.expect("player_info_update")
    c.send("player_loaded")
    settle(a, b, c)
    assert not _waypoints_news(a) and not _waypoints_news(b) and not c.waypoint_log
    assert said_one(a, "gamerule locator_bar true") == tr("commands.gamerule.set", "locator_bar", "true")
    settle(a, b, c)
    assert sorted(_waypoints_news(a, "Bob", "Carol")) == [("track", "Bob", kind, (9, -60, 8)), ("track", "Carol", kind, at)]
    assert sorted(_waypoints_news(c, "Alice", "Bob")) == [("track", "Alice", kind, at), ("track", "Bob", kind, (9, -60, 8))]


@test()
def waypoints_are_listed_and_painted(srv: Server):
    """/waypoint: who is one, with where that is behind a click; a colour by its name, in hex by six digits or by three, and none
    again; a style, and the first one again - each told to who knows of it as somebody who goes and comes; and its errors."""
    (a, b), _ = _waypoints_start(srv, "Alice", "Bob")
    kind, at = WAYPOINT_AT_SPAWN
    _waypoints_quiet(a, b)
    comma = {"text": ", ", "color": "gray"}
    both = tr("commands.waypoint.list.success", 2, "minecraft:overworld",
              {"text": "", "extra": [_waypoints_name("Alice", 8, -60, 8), comma, _waypoints_name("Bob", 8, -60, 8)]})
    got = said_one(a, "waypoint list")
    assert got == both, got
    (none,) = reaches(a, "execute in minecraft:the_nether run waypoint list", (b,))
    assert none == tr("commands.waypoint.list.empty", "minecraft:the_nether"), none
    a.mark_chat_read()

    def painted(line: str, said: dict, *look) -> None:
        got = _waypoints_say(a, "waypoint modify Bob " + line, b)
        assert got == said, (line, got)
        news = _waypoints_news(a, "Bob")
        assert news == [("untrack", "Bob", "empty", None), ("track", "Bob", kind, at) + look], (line, news)
    painted("color red", tr("commands.waypoint.modify.color", {"text": "red", "color": "red"}), 0xFF5555)
    painted("color hex 0a4C7f", tr("commands.waypoint.modify.color", {"text": "0A4C7F", "color": "#0A4C7F"}), 0x0A4C7F)
    painted("color hex F80", tr("commands.waypoint.modify.color", {"text": "FF8800", "color": "#FF8800"}), 0xFF8800)
    painted("style set bowtie", tr("commands.waypoint.modify.style"), 0xFF8800, "minecraft:bowtie")
    painted("style set some:thing/else", tr("commands.waypoint.modify.style"), 0xFF8800, "some:thing/else")
    (icon,) = reaches(a, "data get entity Bob locator_bar_icon", (b,))
    a.mark_chat_read()
    assert "some:thing/else" in shown(icon["with"][-1]) and "-30720" in shown(icon["with"][-1]), icon      # (0xFFFF8800)
    got = said_one(a, "waypoint list")
    assert got["with"][2]["extra"][2]["color"] == "#FF8800", got
    painted("color reset", tr("commands.waypoint.modify.color.reset"), "some:thing/else")
    painted("style reset", tr("commands.waypoint.modify.style"))
    b.go(9.5, -60.0, 8.5)
    settle(a, b)
    assert _waypoints_news(a, "Bob") == [("update", "Bob", kind, (9, -60, 8))]
    assert _waypoints_news(b) == []

    # ---- who is none, and what is none.
    run_command(a, 'summon item 9.5 -60 12.5 {PickupDelay:32767s,Item:{id:"minecraft:stone",count:1}}')
    assert _waypoints_say(a, "waypoint modify @e[type=item,x=9,y=-60,z=12,distance=..9,limit=1] color red", b) == failure(tr("argument.waypoint.invalid"))
    assert _waypoints_say(a, "waypoint modify @e[type=pig,x=9,y=-60,z=12,distance=..9,limit=1] color red", b) == failure(tr("argument.entity.notfound.entity"))
    for word, why in (("12", tr("argument.hexcolor.invalid", "12")), ("12G", tr("command.exception", 'Error at index 0 in: "G"')),
                      ("123x56", tr("command.exception", 'Error at index 1 in: "3x"'))):
        line = "waypoint modify Bob color hex " + word
        said = run_command(a, line)["said"]
        assert said == [failure(why), here(line, len(line))], (word, said)
    line = "waypoint modify Bob color reds"
    said = run_command(a, line)["said"]
    assert said == [failure(tr("argument.color.invalid", "reds")), here(line, len(line))], said


@test()
def waypoints_may_be_mobs():
    """A pig is none until its range says so, or somebody makes it one - which nobody sees while its range is none; it is told of as
    it goes, is gone with its death, and comes back with its chunk as it was, bow tie and all."""
    world = tempfile.mkdtemp(prefix="world-waypoints-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        (a,), _ = _waypoints_start(srv, "Alice")
        run_command(a, f'summon pig 10.5 -60 8.5 {{Tags:[p],PersistenceRequired:1b,{NO_SPEED}}}')
        settle(a)
        assert a.waypoint_log == []
        (pig,) = [e.uuid for e in of_type(a, "kPig").values()]
        near = "@e[tag=p,x=10,y=-60,z=8,distance=..9,limit=1]"
        got = _waypoints_say(a, f"waypoint modify {near} color aqua")
        assert got == tr("commands.waypoint.modify.color", {"text": "aqua", "color": "aqua"}), got
        assert _waypoints_news(a) == [], "its range is none"
        assert said_one(a, "waypoint list")["with"][0] == 2
        _waypoints_say(a, f"attribute {near} minecraft:waypoint_transmit_range base set 100")
        assert _waypoints_news(a) == [("track", pig, "block", (10, -60, 8), 0x55FFFF)]
        _waypoints_say(a, f"waypoint modify {near} style set bowtie")
        _waypoints_quiet(a)
        run_command(a, f"tp {near} 11.5 -60 8.5")
        settle(a)
        assert _waypoints_news(a) == [("update", pig, "block", (11, -60, 8), 0x55FFFF, "minecraft:bowtie")]
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)

        srv = Server(EXE, world=world)
        a = srv.client()
        join(a, "Alice")
        a.send("player_loaded")
        pass_ticks((a,), lambda got: pig in a.waypoints)
        assert a.waypoints[pig] == {"style": "minecraft:bowtie", "color": 0x55FFFF, "kind": "block", "at": (11, -60, 8)}, a.waypoints
        make_op(srv, a, "Alice")
        # Another icon as its whole tag is written to it (/data): its attributes are written again with it, which makes it known anew.
        _waypoints_quiet(a)
        _waypoints_say(a, f"data modify entity {near} locator_bar_icon.color set value 255")
        assert _waypoints_news(a) == [("track", pig, "block", (11, -60, 8), 0x0000FF, "minecraft:bowtie")]
        run_command(a, f"kill {near}")
        pass_ticks((a,), lambda got: pig not in a.waypoints)
        assert said_one(a, "waypoint list")["with"][0] == 1
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def waypoints_have_the_colour_of_their_team(srv: Server):
    """Who joins a team is known anew, in its colour - of a black one in a grey that shows -, and so is who leaves it, and everybody
    of one that is changed in anything; a colour of one's own goes before it."""
    (a, b), _ = _waypoints_start(srv, "Alice", "Bob")
    kind, at = WAYPOINT_AT_SPAWN
    _waypoints_quiet(a, b)

    def told(line: str, *color) -> None:
        run_command(a, line, ticks=4)
        settle(a, b)
        news = _waypoints_news(a, "Bob")
        assert news == [("track", "Bob", kind, at) + color], (line, news)
    run_command(a, "team add reds")
    run_command(a, "team modify reds color red")
    settle(a, b)
    assert _waypoints_news(a) == [], "nobody is of it"
    told("team join reds Bob", 0xFF5555)
    told("team modify reds color black", 0x303030)
    told("team modify reds friendlyFire false", 0x303030)
    _waypoints_say(a, "waypoint modify Bob color white", b)
    _waypoints_quiet(a, b)
    told("team modify reds color blue", 0xFFFFFF)
    _waypoints_say(a, "waypoint modify Bob color reset", b)
    assert _waypoints_news(a, "Bob")[-1] == ("track", "Bob", kind, at, 0x5555FF)
    told("team remove reds")
    assert _waypoints_news(b) == []


@test()
def waypoints_are_of_a_dimension(srv: Server):
    """Who goes to the nether is forgotten in the overworld, and forgets who is there, as it leaves; who follows it finds it there;
    and an icon goes along. Who dies is gone when its body is, and is there again when it comes back."""
    (a, b), _ = _waypoints_start(srv, "Alice", "Bob")
    kind, at = WAYPOINT_AT_SPAWN
    make_op(srv, b, "Bob")
    settle(a, b)
    a.recv_pending_chat()
    _waypoints_say(a, "waypoint modify Bob style set bowtie", b)
    b.recv_pending_chat()
    _waypoints_quiet(a, b)
    cross_over(b, "execute in minecraft:the_nether run tp @s 0.5 80 0.5")
    pass_ticks((a, b), lambda got: a.waypoints == {})
    assert _waypoints_news(a, "Bob") == [("untrack", "Bob", "empty", None)]
    assert _waypoints_news(b, "Alice") == [("untrack", "Alice", "empty", None)] and b.waypoints == {}
    cross_over(a, "execute in minecraft:the_nether run tp @s 4.5 80 0.5")
    pass_ticks((a, b), lambda got: bool(a.waypoints) and bool(b.waypoints))
    assert _waypoints_news(a, "Bob") == [("track", "Bob", "block", (0, 80, 0), "minecraft:bowtie")]
    assert _waypoints_news(b, "Alice") == [("track", "Alice", "block", (4, 80, 0))]
    # Of somebody in another dimension than the line is typed in it is that one's own that is told, and nobody here.
    cross_over(a, "execute in minecraft:overworld run tp @s 8.5 -60 8.5")
    pass_ticks((a, b), lambda got: b.waypoints == {})
    _waypoints_quiet(a, b)
    got = _waypoints_say(a, "waypoint modify Bob color red", b)
    assert got == tr("commands.waypoint.modify.color", {"text": "red", "color": "red"}), got
    assert _waypoints_news(a) == [] and a.waypoints == {}
    cross_over(b, "execute in minecraft:overworld run tp @s 8.5 -60 8.5")
    pass_ticks((a, b), lambda got: bool(a.waypoints) and bool(b.waypoints))
    assert _waypoints_news(a, "Bob") == [("track", "Bob", kind, at, 0xFF5555, "minecraft:bowtie")]

    # ---- death.
    a.recv_pending_chat(), b.recv_pending_chat()
    _waypoints_quiet(a, b)
    run_command(a, "kill Bob")
    pass_ticks((a, b), lambda got: a.waypoints == {})
    assert _waypoints_news(a, "Bob") == [("untrack", "Bob", "empty", None)] and b.waypoints == {}
    b.recv_pending_chat()
    come_back(b)
    b.send("player_loaded")     # (nothing hurts it before: ServerPlayer.isInvulnerableTo)
    settle(a, b)
    assert _waypoints_news(a, "Bob") == [("track", "Bob", kind, at, 0xFF5555, "minecraft:bowtie")]
    assert b.waypoints[mc.offline_uuid("Alice")]["at"] == at
    # ...and of one who does not wait until its body is gone: taken out of the level as it comes back, and there once.
    _waypoints_quiet(a, b)
    b.send("chat_command", mc.mc_str("kill @s"))
    settle(a, b, ticks=2)
    assert b.health <= 0 and mc.offline_uuid("Bob") in a.waypoints, "it is dead, and its twenty ticks are not over"
    come_back(b)
    settle(a, b)
    assert _waypoints_news(a, "Bob") == [("untrack", "Bob", "empty", None), ("track", "Bob", kind, at, 0xFF5555, "minecraft:bowtie")]
    assert _waypoints_news(b, "Alice") == [("untrack", "Alice", "empty", None), ("track", "Alice", kind, at)]


@test()
def waypoints_are_not_what_one_sits_on(srv: Server):
    """What carries a player is not on that one's bar, and is on everybody else's; and is again when it has got off."""
    (a, b), _ = _waypoints_start(srv, "Alice", "Bob")
    run_command(a, f'summon pig 10.5 -60 8.5 {{Tags:[p],attributes:[{NO_SPEED_ATTRIBUTE},{{id:"minecraft:waypoint_transmit_range",base:100.0d}}]}}')
    settle(a, b)
    (pig,) = [e.uuid for e in of_type(a, "kPig").values()]
    assert pig in a.waypoints and pig in b.waypoints, (a.waypoints, b.waypoints)
    near = "@e[tag=p,x=10,y=-60,z=8,distance=..9,limit=1]"
    a.send("chat_command", mc.mc_str(f"ride Alice mount {near}"))
    pass_ticks((a, b), lambda got: pig not in a.waypoints)
    assert pig in b.waypoints
    a.send("chat_command", mc.mc_str("ride Alice dismount"))
    pass_ticks((a, b), lambda got: pig in a.waypoints)


@test()
def waypoints_keep_their_icon(srv: Server):
    """`locator_bar_icon` is a player's as it leaves and as it comes back."""
    (a, b), _ = _waypoints_start(srv, "Alice", "Bob")
    _waypoints_say(a, "waypoint modify Bob color hex 123456", b)
    b.close()
    a.expect("player_info_remove")
    settle(a)
    _waypoints_quiet(a)
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    b.send("player_loaded")
    settle(a, b)
    assert _waypoints_news(a, "Bob")[-1] == ("track", "Bob", *WAYPOINT_AT_SPAWN, 0x123456), a.waypoint_log


@test()
def waypoints_of_who_stays_stay(srv: Server):
    """One of three leaves whom the others came before and after: he is taken off both bars, what the two know of each other goes on,
    each told of the other and not of itself; and who comes then finds both."""
    (a, b, c), _ = _waypoints_start(srv, "Alice", "Bob", "Carol")
    kind, at = WAYPOINT_AT_SPAWN
    everybody = ("Alice", "Bob", "Carol", "Dave")
    _waypoints_quiet(a, c)
    b.close()
    for one in (a, c):
        one.expect("player_info_remove")
    settle(a, c)
    for one in (a, c):
        assert _waypoints_news(one, *everybody) == [("untrack", "Bob", "empty", None)]
    c.go(9.5, -60.0, 8.5)
    settle(a, c)
    assert _waypoints_news(a, *everybody) == [("update", "Carol", kind, (9, -60, 8))]
    assert _waypoints_news(c, *everybody) == []
    a.go(8.5, -60.0, 9.5)
    settle(a, c)
    assert _waypoints_news(c, *everybody) == [("update", "Alice", kind, (8, -60, 9))]
    assert _waypoints_news(a, *everybody) == []
    d = srv.client()
    join(d, "Dave")
    d.send("player_loaded")
    for one in (a, c):
        one.expect("player_info_update")
    settle(a, c, d)
    assert sorted(_waypoints_news(d, *everybody)) == [("track", "Alice", kind, (8, -60, 9)), ("track", "Carol", kind, (9, -60, 8))]
    for one in (a, c):
        assert _waypoints_news(one, *everybody) == [("track", "Dave", kind, at)]
    c.close()
    for one in (a, d):
        one.expect("player_info_remove")
    settle(a, d)
    for one in (a, d):
        assert _waypoints_news(one, *everybody) == [("untrack", "Carol", "empty", None)]


@test(chunk_unload_seconds=1)
def waypoints_go_with_their_chunk(srv: Server):
    """A mob that is one is none while its chunk is out of the world, and is there again with its chunk. Who went far away knows the block
    it stands on until then: it has not moved."""
    (a,), (ja,) = _waypoints_start(srv, "Alice")
    sent_to_chunk(srv, a, ja, "Alice", 408.5, SPAWN[1], 8.5)
    srv.console(f'summon pig 410.5 -60 8.5 {{PersistenceRequired:1b,attributes:[{NO_SPEED_ATTRIBUTE},{{id:"minecraft:waypoint_transmit_range",base:1000.0d}}]}}')
    pass_ticks((a,), lambda got: bool(a.waypoints))
    settle(a)
    (pig,) = a.waypoints
    there = [("track", pig, "block", (410, -60, 8))]
    assert _waypoints_news(a) == there
    sent_to_chunk(srv, a, ja, "Alice", 8.5, SPAWN[1], 8.5)
    pass_ticks((a,), lambda got: a.waypoints == {}, ticks=4000)
    assert _waypoints_news(a) == [("untrack", pig, "empty", None)]
    sent_to_chunk(srv, a, ja, "Alice", 408.5, SPAWN[1], 8.5)
    pass_ticks((a,), lambda got: pig in a.waypoints, ticks=2000)
    assert _waypoints_news(a) == there


@test()
def waypoints_of_the_tame_have_their_owners_colour(srv: Server):
    """A tame wolf's team is its owner's (TamableAnimal.getTeam), and is asked for where somebody comes to know of it: red while its
    owner is on the server, none when that one has left, and red again when it is back. Of such a change itself nobody is told."""
    (a, b), _ = _waypoints_start(srv, "Alice", "Bob")
    run_command(a, "team add reds")
    run_command(a, "team modify reds color red")
    run_command(a, "team join reds Bob", ticks=4)
    settle(a, b)
    _waypoints_quiet(a, b)
    owner = ",".join(map(str, struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid("Bob")))))
    run_command(a, f'summon wolf 10.5 -60 8.5 {{Sitting:1b,Owner:[I;{owner}],attributes:[{NO_SPEED_ATTRIBUTE},'
                   '{id:"minecraft:waypoint_transmit_range",base:5.0d}]}')
    settle(a, b)
    (wolf,) = [e.uuid for e in of_type(a, "kWolf").values()]

    def anew(*color) -> None:
        """She goes out of its range, and comes back."""
        assert _waypoints_news(a) == [], "nobody was told"
        a.go(4.5, -60.0, 8.5)
        settle(a)
        assert _waypoints_news(a) == [("untrack", wolf, "empty", None)]
        a.go(8.5, -60.0, 8.5)
        settle(a)
        assert _waypoints_news(a) == [("track", wolf, "block", (10, -60, 8)) + color]
    assert _waypoints_news(a) == [("track", wolf, "block", (10, -60, 8), 0xFF5555)]
    anew(0xFF5555)
    b.close()
    a.expect("player_info_remove")
    settle(a)
    assert _waypoints_news(a, "Bob") == [("untrack", "Bob", "empty", None)]
    anew()
    b = srv.client()
    join(b, "Bob")
    b.send("player_loaded")
    a.expect("player_info_update")
    settle(a, b)
    assert {news[1] for news in _waypoints_news(a, "Bob")} == {"Bob"}
    anew(0xFF5555)
