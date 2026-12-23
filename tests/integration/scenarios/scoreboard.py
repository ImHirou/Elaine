# SPDX-License-Identifier: GPL-3.0-or-later
# The scoreboard (docs/conventions/records.md, "The scoreboard"): /scoreboard, /trigger, what counts, who is told what of it. (Those
# that need teams type /team; the one that counts a statistic needs what counts them.)


def _board_start(srv: Server, *names: str) -> list:
    """These players, in the world; the first is an operator."""
    clients = [srv.client() for _ in names]
    for c, name in zip(clients, names):
        join(c, name)
    if len(clients) > 1:
        clients[0].expect("player_info_update")
    for c in clients:
        c.send("player_loaded")
    settle(*clients)
    make_op(srv, clients[0], names[0])
    return clients


def _pass(*clients: Client, ticks: int = 4) -> None:
    """What settle() waits for, passing over whatever else has come: an answer that is on its way - to a click, to a mode that somebody
    else was given - is no mistake here."""
    for _ in range(ticks):
        for c in clients:
            told_by(c, ticks=1)


def _score_board(c: Client, line: str) -> list:
    return run_command(c, "scoreboard " + line)["said"]


def _shown_objective(name: str, title=None) -> dict:
    """Objective.getFormattedDisplayName: its title in brackets, its name under the mouse."""
    title = title if isinstance(title, dict) else {"text": title or name}
    return tr("chat.square_brackets", title | {"hover_event": {"action": "show_text", "value": name}})


def _holder(name: str) -> dict:
    """ScoreHolder.getFeedbackDisplayName, of a player: its name, under the mouse what its scores are kept by."""
    return player_name(name) | {"hover_event": {"action": "show_text", "value": name}}


def _value(c: Client, owner: str, objective: str):
    score = c.scores.get((owner, objective))
    return score and score["value"]


@test()
def scoreboard_is_written_and_shown(srv: Server):
    """Every way of writing /scoreboard: what it says, and what the clients are told - of an objective that is shown, and of no
    other; an operator and who is none alike."""
    a, b = _board_start(srv, "Alice", "Bob")
    kills = _shown_objective("kills")
    assert _score_board(a, "objectives list") == [tr("commands.scoreboard.objectives.list.empty")]
    assert _score_board(a, "objectives add kills dummy") == [tr("commands.scoreboard.objectives.add.success", kills)]
    assert _score_board(a, "objectives add kills dummy") == [failure(tr("commands.scoreboard.objectives.add.duplicate"))]
    assert _score_board(a, "players set Alice nothing 1") == [failure(tr("arguments.objective.notFound", "nothing"))]
    assert _score_board(a, "players set Alice kills 5") == [tr("commands.scoreboard.players.set.success.single", kills, _holder("Alice"), 5)]
    assert _score_board(a, "players set Bob,#fake kills 5")[0]["translate"].endswith("set.success.single")      # (a name is anything up to a space)
    _pass(b)
    assert not b.objectives and not b.score_packets, b.score_packets
    # ---- shown: the objective, where, and the scores there are
    assert _score_board(a, "objectives setdisplay sidebar kills") == [tr("commands.scoreboard.objectives.display.set", "sidebar", "kills")]
    assert _score_board(a, "objectives setdisplay sidebar kills") == [failure(tr("commands.scoreboard.objectives.display.alreadySet"))]
    _pass(b)
    for c in (a, b):
        assert c.objectives == {"kills": {"title": "kills", "render": "integer", "format": None}}, c.objectives
        assert c.shown_objectives == {"sidebar": "kills"} and [name for name, _ in c.score_packets[:2]] == ["set_objective", "set_display_objective"]
        assert _value(c, "Alice", "kills") == 5 and len(c.scores) == 2, c.scores
    # ---- each number; what is counted together is said together, and "*" is everybody who has a score
    assert _score_board(a, "players add @a kills 2") == [tr("commands.scoreboard.players.add.success.multiple", 2, kills, 2)]
    assert _score_board(a, "players remove Alice kills 10") == [tr("commands.scoreboard.players.remove.success.single", 10, kills, _holder("Alice"), -3)]
    assert _score_board(a, "players get Alice kills") == [tr("commands.scoreboard.players.get.success", _holder("Alice"), -3, kills)]
    assert _score_board(a, "players get #nobody kills") == [failure(tr("commands.scoreboard.players.get.null", "kills", "#nobody"))]
    assert _score_board(a, "players get * kills") == [failure(tr("argument.scoreHolder.empty"))]
    assert _score_board(a, "players set Alice kills 0") == [tr("commands.scoreboard.players.set.success.multiple", kills, 0, 0)]   # (vanilla's: of what is nought nobody is counted)
    assert _score_board(a, "players set * kills 2147483647") == [tr("commands.scoreboard.players.set.success.multiple", kills, 3, 2147483647)]
    _score_board(a, "players add Alice kills 1")
    assert _score_board(a, "players reset Bob,#fake") == [tr("commands.scoreboard.players.reset.all.single", "Bob,#fake")]
    _pass(b)
    assert {who: s["value"] for (who, _), s in b.scores.items()} == {"Alice": -2147483648, "Bob": 2147483647}, b.scores
    # ---- how it is shown
    assert _score_board(a, 'objectives modify kills displayname {text:"Kills",color:"red"}') == \
        [tr("commands.scoreboard.objectives.modify.displayname", "kills", _shown_objective("kills", {"text": "Kills", "color": "red"}))]
    assert _score_board(a, 'objectives modify kills displayname {text:"Kills",color:"red"}') == []
    red = _shown_objective("kills", {"text": "Kills", "color": "red"})
    assert _score_board(a, "objectives modify kills rendertype hearts") == [tr("commands.scoreboard.objectives.modify.rendertype", red)]
    assert _score_board(a, "objectives modify kills numberformat styled {bold:true}") == [tr("commands.scoreboard.objectives.modify.objectiveFormat.set", "kills")]
    _score_board(a, 'players display name Alice kills "The one"')
    _score_board(a, "players display numberformat Bob kills blank")
    _pass(b)
    assert b.objectives["kills"]["render"] == "hearts" and b.objectives["kills"]["title"] == {"text": "Kills", "color": "red"}
    assert b.objectives["kills"]["format"]["type"] == "minecraft:styled", b.objectives
    assert b.scores[("Alice", "kills")]["display"] == "The one" and b.scores[("Bob", "kills")]["format"] == {"type": "minecraft:blank"}, b.scores
    # ---- in more places, and in none
    _score_board(a, "objectives setdisplay list kills")
    _score_board(a, "objectives setdisplay sidebar.team.red kills")
    assert _score_board(a, "objectives setdisplay sidebar") == [tr("commands.scoreboard.objectives.display.cleared", "sidebar")]
    assert _score_board(a, "objectives setdisplay sidebar") == [failure(tr("commands.scoreboard.objectives.display.alreadyEmpty"))]
    _pass(b)
    assert b.shown_objectives == {"list": "kills", "sidebar.team.red": "kills"} and len(b.scores) == 2
    _score_board(a, "objectives setdisplay list")
    _score_board(a, "objectives setdisplay sidebar.team.red")
    _pass(b)
    assert not b.objectives and not b.scores, (b.objectives, b.scores)
    assert _score_board(a, "objectives remove kills") == [tr("commands.scoreboard.objectives.remove.success", red)]
    assert _score_board(a, "players list Bob") == [tr("commands.scoreboard.players.list.entity.empty", _holder("Bob"))]


@test()
def scoreboard_operations(srv: Server):
    """/scoreboard players operation: each of the nine, in Java's int; a score that is asked for is there from then on; a division by
    nought in the middle leaves what was done; a read-only score is no target, and gives its number all the same."""
    (a,) = _board_start(srv, "Alice")
    for line in ("objectives add x dummy", "objectives add y dummy", "objectives add hp health", "objectives setdisplay sidebar x",
                 "objectives setdisplay list y"):
        _score_board(a, line)
    for x, op, y, is_x, is_y in ((7, "=", 3, 3, 3), (7, "+=", 2147483647, -2147483642, 2147483647), (7, "-=", 9, -2, 9), (-7, "*=", 3, -21, 3), (-7, "/=", 2, -4, 2),
                                 (-7, "%=", 3, 2, 3), (7, "%=", -3, -2, -3), (7, "<", 3, 3, 3), (7, ">", 3, 7, 3), (7, "><", 3, 3, 7), (-2147483648, "/=", -1, -2147483648, -1)):
        _score_board(a, f"players set #a x {x}")
        _score_board(a, f"players set #b y {y}")
        assert _score_board(a, f"players operation #a x {op} #b y") == [tr("commands.scoreboard.players.operation.success.single", _shown_objective("x"), "#a", is_x)], op
        assert (_value(a, "#a", "x"), _value(a, "#b", "y")) == (is_x, is_y), (op, a.scores)
    # Two targets, sources that have no score yet - and have one by then.
    _score_board(a, "players set #zero y 0")
    said = _score_board(a, "players operation #a x += #new y")
    assert said[0]["translate"].endswith("operation.success.single") and _score_board(a, "players get #new y")[0]["with"][1] == 0
    _score_board(a, "players set #a x 5")
    assert _score_board(a, "players operation #a x /= #zero y") == [failure(tr("arguments.operation.div0"))]
    assert _score_board(a, "players operation #a hp = #zero y") == [failure(tr("arguments.objective.readonly", "hp"))]
    assert _score_board(a, "players set #a hp 1") == [failure(tr("arguments.objective.readonly", "hp"))]
    assert _score_board(a, "players operation #a x == #zero y")[0] == failure(tr("arguments.operation.invalid"))


@test()
def scoreboard_counts_what_a_player_is(srv: Server):
    """The criteria a player's own tick keeps - health, food, air, armor, xp, level: a score when the number changes, not as the
    objective is made -, and the deaths and kills; a new body begins again."""
    a, b = _board_start(srv, "Alice", "Bob")
    run_command(a, "gamemode survival Bob")
    run_command(a, "gamerule minecraft:natural_health_regeneration false")      # (or it is another number before both have read it)
    kinds = ("health", "food", "air", "armor", "xp", "level", "deathCount", "playerKillCount", "totalKillCount")
    for slot, kind in zip(("list", "sidebar", "below_name", "sidebar.team.red", "sidebar.team.blue", "sidebar.team.green", "sidebar.team.gold", "sidebar.team.aqua",
                           "sidebar.team.gray"), kinds):
        _score_board(a, f"objectives add {kind} {kind}")
        _score_board(a, f"objectives setdisplay {slot} {kind}")
    _pass(a, b)
    assert not a.scores and a.objectives["health"]["render"] == "hearts" and a.objectives["food"]["render"] == "integer", (a.scores, a.objectives)
    run_command(a, "damage Bob 3")
    pass_ticks((a, b), lambda got: _value(a, "Bob", "health") is not None)
    assert _value(a, "Bob", "health") == _value(b, "Bob", "health") == math.ceil(b.health) == 17, (a.scores, b.health)
    run_command(a, "item replace entity Bob armor.chest with diamond_chestplate")
    run_command(a, "experience add Bob 100 points")
    pass_ticks((a, b), lambda got: _value(a, "Bob", "armor") == 8 and _value(a, "Bob", "level") is not None)
    assert _value(a, "Bob", "xp") == 100 and _value(a, "Bob", "level") == b.xp[2], (a.scores, b.xp)
    assert _value(a, "Alice", "health") is None, a.scores
    run_command(a, "effect give Bob minecraft:hunger 30 255")
    pass_ticks((a, b), lambda got: _value(a, "Bob", "food") is not None)
    pass_ticks((a, b), lambda got: _value(a, "Bob", "food") == b.food)
    run_command(a, "effect clear Bob")
    # Under water, a bubble a tick.
    run_command(a, "tp Bob 12.5 -60 12.5")
    told_by(b)
    run_command(a, "fill 11 -60 11 13 -58 13 water")
    pass_ticks((a, b), lambda got: (_value(a, "Bob", "air") or 300) < 290)
    run_command(a, "fill 11 -60 11 13 -58 13 air")
    # ---- a mob that is killed counts for who killed it; a player for both
    run_command(a, "summon pig 8 -60 12")
    run_command(a, "damage @e[type=pig,limit=1] 100 minecraft:player_attack by Alice")
    pass_ticks((a, b), lambda got: _value(a, "Alice", "totalKillCount") == 1)
    assert _value(a, "Alice", "playerKillCount") is None, a.scores
    run_command(a, "damage Bob 1000 minecraft:player_attack by Alice")
    pass_ticks((a, b), lambda got: _value(a, "Bob", "deathCount") == 1)
    pass_ticks((a, b), lambda got: _value(a, "Bob", "health") == 0)
    assert (_value(a, "Alice", "playerKillCount"), _value(a, "Alice", "totalKillCount")) == (1, 2), a.scores
    # ---- who dies by itself counts for nobody
    back = len(b.respawns)
    b.send("client_command", mc.varint(0))
    pass_ticks((a, b), lambda got: len(b.respawns) > back and _value(a, "Bob", "health") == 20 and _value(a, "Bob", "food") == 20 and _value(a, "Bob", "xp") == 0)
    b.send("player_loaded")
    run_command(a, "kill Bob")
    pass_ticks((a, b), lambda got: _value(a, "Bob", "deathCount") == 2)
    assert (_value(a, "Alice", "playerKillCount"), _value(a, "Alice", "totalKillCount")) == (1, 2), a.scores
    pass_ticks((a, b), lambda got: a.scores == b.scores)


@test()
def scoreboard_counts_kills_by_team(srv: Server):
    """teamkill.<colour> is the killer's, by the colour of the team of who died; killedByTeam.<colour> is theirs who died - a mob's too,
    by its UUID, for as long as there is one."""
    a, b = _board_start(srv, "Alice", "Bob")
    for line in ("add blues", "modify blues color blue", "add reds", "modify reds color red", "join reds Alice", "join blues Bob", "add plain"):
        run_command(a, "team " + line)
    for slot, kind in (("list", "teamkill.blue"), ("sidebar", "killedByTeam.red"), ("below_name", "teamkill.red")):
        _score_board(a, f"objectives add {kind} {kind}")
        _score_board(a, f"objectives setdisplay {slot} {kind}")
    run_command(a, "gamemode survival Bob")
    run_command(a, "damage Bob 1000 minecraft:player_attack by Alice")
    pass_ticks((a, b), lambda got: _value(a, "Bob", "killedByTeam.red") == 1)
    assert {key: s["value"] for key, s in a.scores.items()} == {("Alice", "teamkill.blue"): 1, ("Bob", "killedByTeam.red"): 1}, a.scores
    run_command(a, "summon pig 8 -60 12")
    run_command(a, "damage @e[type=pig,limit=1] 100 minecraft:player_attack by Alice")
    pass_ticks((a, b), lambda got: len(a.scores) == 3)
    pass_ticks((a, b), lambda got: len(a.scores) == 2)                # (the pig is gone, and its score with it)
    assert _value(a, "Bob", "killedByTeam.red") == 1, a.scores
    pass_ticks((a, b), lambda got: a.scores == b.scores)


@test()
def scoreboard_counts_a_statistic(srv: Server):
    """An objective of a statistic: what goes up in every tick of a player is one packet a tick, and a line reads it as it is by
    then."""
    a, b = _board_start(srv, "Alice", "Bob")
    _score_board(a, "objectives add played minecraft.custom:minecraft.play_time")
    _score_board(a, "objectives setdisplay sidebar played")
    pass_ticks((a, b), lambda got: (_value(b, "Bob", "played") or 0) >= 20)
    mark, was = len(b.score_packets), _value(b, "Bob", "played")
    _pass(b, ticks=10)
    told = [p["value"] for name, p in b.score_packets[mark:] if name == "set_score" and p["owner"] == "Bob"]
    assert told == list(range(was + 1, was + 1 + len(told))) and len(told) >= 9, (was, told)


@test()
def scoreboard_of_two_dimensions(srv: Server):
    """One scoreboard for the server: two dimensions that add to one score at once lose nothing, each hears of what the other wrote, and
    a selector finds who is over there."""
    a, b = _board_start(srv, "Alice", "Bob")
    b.order = []
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
    crossed(b, said=False)
    b.send("player_loaded")
    _pass(a, b)
    a.mark_chat_read()
    make_op(srv, b, "Bob")
    _pass(a)
    _score_board(a, "objectives add sum dummy")
    _score_board(a, "objectives setdisplay sidebar sum")
    pass_ticks((a, b), lambda got: "sum" in b.objectives)
    each = 150
    for _ in range(each // 10):
        for c in (a, b):
            c.send_together(*(("chat_command", mc.mc_str("scoreboard players add #sum sum 1")) for _ in range(10)))
    pass_ticks((a, b), lambda got: _value(a, "#sum", "sum") == _value(b, "#sum", "sum") == 2 * each)
    values = [p["value"] for name, p in b.score_packets if name == "set_score"]
    assert values == sorted(set(values)), values                      # (each hears them in their order, and none twice)
    # ---- who is over there, by a selector and by name, and by what score it has
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str("scoreboard players set @a sum 7"))
    pass_ticks((a, b), lambda got: _value(a, "Bob", "sum") == _value(b, "Alice", "sum") == 7)
    assert tr("commands.scoreboard.players.set.success.multiple", _shown_objective("sum"), 2, 7) in a.said(mark), a.said(mark)
    a.send("chat_command", mc.mc_str("scoreboard players set bOB sum 9"))
    pass_ticks((a, b), lambda got: _value(a, "Bob", "sum") == 9)
    a.send("chat_command", mc.mc_str("scoreboard players add @a[scores={sum=8..}] sum 1"))
    pass_ticks((a, b), lambda got: _value(a, "Bob", "sum") == 10)
    assert _value(a, "Alice", "sum") == 7, a.scores


@test()
def scoreboard_lines_keep_their_order_over_two_dimensions(srv: Server):
    """Lines that are typed one behind the other, with somebody in the nether: whom `scores` lets through is who has them as the line
    is typed, and what one line writes the next one reads."""
    a, b = _board_start(srv, "Alice", "Bob")
    b.order = []
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
    crossed(b, said=False)
    b.send("player_loaded")
    _pass(a, b)
    a.mark_chat_read()
    _score_board(a, "objectives add x dummy")
    _score_board(a, "objectives setdisplay sidebar x")

    def typed(*lines: str, then) -> None:
        """All of these in one write, so that one loop reads them; until `then` is so, and that it stays so."""
        a.send_together(*(("chat_command", mc.mc_str(line)) for line in lines))
        pass_ticks((a, b), then)
        _pass(a, b, ticks=10)
        assert then(None), (lines, a.scores, b.xp)
    # Everybody, then one of them by name.
    typed("scoreboard players set @a x 0", "scoreboard players set Bob x 5", then=lambda _: (_value(b, "Alice", "x"), _value(b, "Bob", "x")) == (0, 5))
    # Who has five pays them once.
    typed(*["scoreboard players remove @a[scores={x=5..}] x 5"] * 3, "scoreboard players add #done x 1",
          then=lambda _: (_value(b, "#done", "x"), _value(b, "Bob", "x")) == (1, 0))
    # Who pays is given what they paid for: the levels are given where Bob is, a loop or two after the line behind has taken the price.
    typed("scoreboard players set Bob x 5", then=lambda _: _value(b, "Bob", "x") == 5)
    typed("experience add @a[scores={x=5..}] 3 levels", "scoreboard players remove @a[scores={x=5..}] x 5",
          "experience add @a[scores={x=5..}] 40 levels", then=lambda _: (b.xp and b.xp[2], _value(b, "Bob", "x")) == (3, 0))


@test()
def scoreboard_forgets_who_died_while_a_line_was_on_its_way(srv: Server):
    """A line that writes a score of every armor stand, once a tick, and in another dimension than they are: one that goes between that
    dimension's answer and the line has no score behind it. (What is killed and lies there for a second is named by no @e meanwhile: an
    armor stand is gone at once, as an item is, or a mob that despawns.)"""
    a, b = _board_start(srv, "Alice", "Bob")
    b.order = []
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
    crossed(b, said=False)
    b.send("player_loaded")
    _pass(a, b)
    a.mark_chat_read()
    make_op(srv, b, "Bob")
    _pass(a)
    _score_board(a, "objectives add age dummy")
    _score_board(a, "objectives setdisplay sidebar age")
    stands = 12
    for n in range(stands):
        b.send("chat_command", mc.mc_str(f"summon armor_stand {2 + n}.5 70 12.5 {{NoGravity:1b}}"))
    pass_ticks((a, b), lambda got: len(of_type(b, "kArmorStand")) == stands)
    # A server that stands leads its games loop by loop: what Bob says in the loop in which the line is carried out over here is as often
    # ahead of that as behind it.
    run_command(a, "tick freeze")
    for left in range(stands - 1, -1, -1):
        for n in range(8):
            a.send("chat_command", mc.mc_str("scoreboard players add @e[type=armor_stand] age 1"))
            if n == 4:
                b.send("chat_command", mc.mc_str("kill @e[type=armor_stand,distance=..60,limit=1]"))
            _pass(a, b, ticks=1)
        pass_ticks((a, b), lambda got: len(of_type(b, "kArmorStand")) == left)
        assert len(a.scores) >= left, (left, a.scores)
    pass_ticks((a, b), lambda got: not a.scores and not b.scores, ticks=1200)
    _pass(a, b, ticks=10)
    assert not a.scores, a.scores


@test()
def scoreboard_goes_along(srv: Server):
    """A client keeps its scoreboard when its level is made anew: who changes its dimension is told nothing of it, and what changed
    while it was on its way once, where it arrives - each score as it is by then. Who comes back from death is told nothing either."""
    a, b = _board_start(srv, "Alice", "Bob")
    for line in ("objectives add x dummy", "objectives add y dummy", "objectives setdisplay sidebar x", "players set #a x 1"):
        _score_board(a, line)
    _pass(b)

    def sent(place: str, *lines: str) -> list:
        """Bob goes there, and the lines behind it are read by the game he leaves in the same loop. What he is told of the scoreboard."""
        chat, mark = len(a.chat), len(b.score_packets)
        b.order = []
        a.send_together(*(("chat_command", mc.mc_str(line)) for line in (f"execute in minecraft:{place} run tp Bob 8.5 70 8.5", *lines)))
        crossed(b, said=False)
        b.send("player_loaded")
        pass_ticks((a, b), lambda got: len(a.said(chat)) >= 1 + len(lines) and b.scores == a.scores)
        _pass(b)
        return b.score_packets[mark:]
    assert sent("the_nether") == []
    assert sent("overworld") == []
    told = sent("the_nether", *(f"scoreboard players set #a x {n}" for n in range(2, 6)), "scoreboard objectives setdisplay list y", "scoreboard players set #b y 3",
                "scoreboard players reset #a x")
    assert b.scores.keys() == {("#b", "y")} and b.shown_objectives == {"sidebar": "x", "list": "y"} == a.shown_objectives, (b.scores, told)
    assert len([p for name, p in told if name == "set_objective"]) == 1, told
    # ---- there and back while a score goes up all the time: each number it hears is a later one, and the last is the last there is
    _score_board(a, "players set #n x 0")
    mark = len(b.score_packets)
    for n in range(6):
        b.order = []
        a.send("chat_command", mc.mc_str(f"execute in minecraft:{'overworld' if n % 2 == 0 else 'the_nether'} run tp Bob 8.5 70 8.5"))
        for _ in range(40):
            a.send("chat_command", mc.mc_str("scoreboard players add #n x 1"))
        crossed(b, said=False)
        b.send("player_loaded")
        pass_ticks((a, b), lambda got: _value(a, "#n", "x") == _value(b, "#n", "x") == 40 * (n + 1))
    heard = [p["value"] for name, p in b.score_packets[mark:] if name == "set_score" and p["owner"] == "#n"]
    assert heard == sorted(set(heard)) and heard[-1] == 240 and len(heard) == len(b.score_packets) - mark, b.score_packets[mark:]
    mark = len(b.score_packets)
    reaches(a, "kill Bob", (b,))
    pass_ticks((a, b), lambda got: b.death_message is not None)
    back = len(b.respawns)
    b.send("client_command", mc.varint(0))
    pass_ticks((a, b), lambda got: len(b.respawns) > back)
    _pass(b)
    assert b.score_packets[mark:] == [], b.score_packets[mark:]
    _score_board(a, "players set #a x 9")
    pass_ticks((a, b), lambda got: _value(b, "#a", "x") == 9)


@test()
def scoreboard_is_kept_with_the_world():
    """scoreboard.bin: what there was when the server stopped is there when it starts again, in the same order, and who joins is told of
    it - the teams, then what is shown."""
    world = tempfile.mkdtemp(prefix="world-scores-")
    srv = None
    try:
        srv = Server(EXE, world=world)
        (a,) = _board_start(srv, "Alice")
        for line in ("objectives add kills dummy Kills", "objectives add home trigger", "objectives add hp health", "objectives add dug minecraft.mined:minecraft.stone",
                     "players set Alice kills 4", "players set #fake kills -1", "players enable Alice home", 'players display name #fake kills "F"',
                     "objectives modify kills numberformat fixed X", "objectives setdisplay sidebar kills"):
            _score_board(a, line)
        was, listed = (a.objectives, a.shown_objectives, a.scores), _score_board(a, "objectives list")
        assert len(was[2]) == 2 and listed[0]["with"][0] == 4, (was, listed)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        assert os.path.exists(os.path.join(world, "scoreboard.bin"))

        srv = Server(EXE, world=world)
        (a,) = _board_start(srv, "Alice")
        assert (a.objectives, a.shown_objectives, a.scores) == was, (a.objectives, a.shown_objectives, a.scores)
        assert _score_board(a, "objectives list") == listed
        assert run_command(a, "trigger home")["said"] == [tr("commands.trigger.simple.success", _shown_objective("home"))]
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def scoreboard_of_a_vanilla_world_is_imported():
    """data/minecraft/scoreboard.dat (ScoreboardSaveData): objectives, scores, what is shown, teams."""
    import gzip
    world = tempfile.mkdtemp(prefix="world-scores-old-")
    srv = None
    try:
        anvil_world(world)
        with open(os.path.join(world, "data", "minecraft", "scoreboard.dat"), "wb") as f:
            f.write(gzip.compress(anvil_named({"DataVersion": mc.META["world_version"], "data": {
                "Objectives": [{"Name": "kills", "CriteriaName": "totalKillCount", "DisplayName": "Kills", "RenderType": "hearts"}],
                "PlayerScores": [{"Name": "Alice", "Objective": "kills", "Score": 12, "Locked": mc.Byte(0)}],
                "DisplaySlots": {"list": "kills"},
                "Teams": [{"Name": "reds", "DisplayName": "Reds", "TeamColor": "red", "Players": ["Alice"]}]}})))
        srv = Server(EXE, world=world, start_timeout=30)
        (a,) = _board_start(srv, "Alice")
        assert a.objectives == {"kills": {"title": "Kills", "render": "hearts", "format": None}} and a.shown_objectives == {"list": "kills"}, a.objectives
        assert _value(a, "Alice", "kills") == 12 and a.teams["reds"]["members"] == {"Alice"} and a.teams["reds"]["color"] == "red", (a.scores, a.teams)
        assert srv.stop() == 0, srv.read_log()
        os.unlink(srv.log.name)
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(world, ignore_errors=True)


@test()
def scoreboard_trigger(srv: Server):
    """/trigger, which anybody may type: a trigger that was enabled for them, once; and what is suggested of them."""
    a, b = _board_start(srv, "Alice", "Bob")
    for line in ("objectives add home trigger", "objectives add plain dummy", "objectives setdisplay sidebar home"):
        _score_board(a, line)
    home = _shown_objective("home")

    def typed(line: str) -> list:
        return run_command(b, "trigger " + line)["said"]
    assert typed("plain") == [failure(tr("commands.trigger.failed.invalid"))]
    assert typed("home") == [failure(tr("commands.trigger.failed.unprimed"))]
    assert suggestions(b, "/trigger ") == (0, 0, []) and suggestions(a, "/scoreboard players enable Bob ") == (31, 0, ["home"])
    assert _score_board(a, "players enable Bob plain") == [failure(tr("commands.scoreboard.players.enable.invalid"))]
    assert _score_board(a, "players enable Bob home") == [tr("commands.scoreboard.players.enable.success.single", home, _holder("Bob"))]
    assert _score_board(a, "players enable Bob home") == [failure(tr("commands.scoreboard.players.enable.failed"))]
    assert suggestions(b, "/trigger ") == (9, 0, ["home"])
    assert typed("home") == [tr("commands.trigger.simple.success", home)] and _value(b, "Bob", "home") == 1
    assert typed("home set 5") == [failure(tr("commands.trigger.failed.unprimed"))]
    for line, said, value in (("home add 6", "add", 7), ("home set -2", "set", -2)):
        _score_board(a, "players enable @a home")
        assert typed(line) == [tr(f"commands.trigger.{said}.success", home, int(line.split()[-1]))]
        assert _value(b, "Bob", "home") == value, b.scores
    # ---- who is no player triggers nothing, and is told so before anybody asks which objective
    since = len(srv.read_log())
    srv.console("trigger nothing")
    srv.wait_log("A player is required to run this command here", since=since)
    run_command(a, 'setblock 8 -60 12 repeating_command_block{auto:1b,Command:"trigger nothing"}', ticks=6)
    assert "permissions.requires.player" in block_data(srv, (8, -60, 12), "LastOutput")


@test()
def scoreboard_counts_for_who_is_elsewhere(srv: Server):
    """A kill is theirs who hurt it last, though they have gone to another dimension since; and an objective that keeps its names
    up to date says what whoever is counted is called."""
    a, b = _board_start(srv, "Alice", "Bob")
    pig = "damage @e[type=pig,limit=1] %d minecraft:player_attack by Alice"
    for line in ("objectives add plain totalKillCount", "objectives add kills totalKillCount", "objectives modify kills displayautoupdate true",
                 "objectives setdisplay list plain", "objectives setdisplay sidebar kills"):
        _score_board(a, line)
    run_command(a, "summon pig 8 -60 12 {NoAI:1b}")
    run_command(a, pig % 100)
    pass_ticks((a, b), lambda got: _value(b, "Alice", "kills") == 1)
    assert b.scores[("Alice", "kills")]["display"] == player_name("Alice") and b.scores[("Alice", "plain")]["display"] is None, b.scores
    pass_ticks((a, b), lambda got: not of_type(a, "kPig"))
    # (In a world that stands: who hurt it is forgotten after a hundred of its own ticks.)
    run_command(a, "tick freeze")
    run_command(a, "summon pig 8 -60 12 {NoAI:1b}")
    run_command(a, pig % 1)
    cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 70 8.5")
    a.send("player_loaded")
    _pass(a, b)
    a.mark_chat_read()
    assert _value(a, "Alice", "kills") == 1, a.scores
    reaches(a, "kill @e[type=pig]", (b,))
    pass_ticks((a, b), lambda got: _value(a, "Alice", "kills") == _value(b, "Alice", "kills") == 2)
    assert a.scores == b.scores and a.scores[("Alice", "kills")]["display"] == player_name("Alice"), (a.scores, b.scores)


@test()
def scoreboard_in_a_text(srv: Server):
    """A score in a text is what it is when the text is said: of a name, of whom a selector names, of each who reads it ("*"), in the
    objective's format or its own; one that is not there is nothing. A sign that may, and a boss bar, keep it as it was then."""
    a, b = _board_start(srv, "Alice", "Bob")
    for line in ("objectives add x dummy", "players set Alice x 3", "players set Bob x 4", "players set #f x 5", 'players display numberformat #f x fixed "five"',
                 "objectives modify x numberformat styled {color:\"red\"}"):
        _score_board(a, line)

    def told(of: str, more: str = "", to: str = "@a") -> tuple:
        marks = [len(c.chat) for c in (a, b)]
        run_command(a, f'tellraw {to} {{score:{{name:"{of}",objective:"x"}}{more}}}')
        _pass(b)
        got = tuple(c.said(mark) for c, mark in zip((a, b), marks))
        for c in (a, b):
            c.mark_chat_read()
        return got
    red = lambda n: {"text": str(n), "color": "red"}
    assert told("Alice") == ([red(3)], [red(3)])
    assert told("@a[name=Bob]") == ([red(4)], [red(4)])
    assert told("*") == ([red(3)], [red(4)])
    assert told("#f") == (["five"], ["five"])
    assert told("nobody") == ([""], [""])
    assert told("Alice", ',color:"blue",extra:["!"]') == ([{"text": "3", "color": "blue", "extra": ["!"]}],) * 2
    assert told("@a", to="Alice") == ([failure(tr("argument.entity.toomany"))], [])
    run_command(a, 'bossbar add bar ["",{score:{name:"Alice",objective:"x"}}]')
    assert said_one(a, "bossbar list")["with"][1]["with"][0]["extra"] == [red(3)]
    for op, line in ((0, {"score": {"name": "Alice", "objective": "x"}}), (1, red(3))):
        run_command(a, f'setblock 8 -60 {12 + op} oak_sign{{allow_op_features:{op}b,front_text:{{messages:[{{score:{{name:"Alice",objective:"x"}}}},"","",""]}}}}')
        said = said_one(a, f"data get block 8 -60 {12 + op} front_text.messages[0]")
        assert ("score" in str(said)) == (op == 0), said
    # ---- "*" is whoever the source is: who types the line, from wherever it is run; a console and a sign are nobody
    star = '{score:{name:"*",objective:"x"}}'
    _score_board(a, "players set Alice x 8")
    run_command(a, f'bossbar set bar name ["",{star}]')
    assert said_one(a, "bossbar list")["with"][1]["with"][0]["extra"] == [red(8)]
    _score_board(a, f"objectives add own dummy {star}")
    reaches(a, f"execute in minecraft:the_nether run scoreboard objectives add far dummy {star}", (b,))
    srv.console(f"scoreboard objectives add nobodys dummy {star}")
    srv.typed()
    _pass(a, b)
    a.mark_chat_read()
    for slot, name in (("list", "own"), ("sidebar", "far"), ("below_name", "nobodys")):
        _score_board(a, f"objectives setdisplay {slot} {name}")
    assert [a.objectives[name]["title"] for name in ("own", "far", "nobodys")] == [red(8), red(8), ""], a.objectives
    run_command(a, f'setblock 8 -60 14 oak_sign{{allow_op_features:1b,front_text:{{messages:[{star},"","",""]}}}}')
    said = said_one(a, "data get block 8 -60 14 front_text.messages[0]")
    assert "score" not in str(said) and "8" not in str(said["with"][-1]), said


@test()
def scoreboard_in_a_book(srv: Server):
    """A page has the scores there are when its book is opened, or laid on a lectern; "*" is who does that. Who is no operator names
    nobody by a selector - such a page stays as it was written, as one does whose selector names several -, but for a lectern, which
    asks as a game master."""
    a, b = _board_start(srv, "Alice", "Bob")
    for line in ("objectives add x dummy", "players set Alice x 3", "players set Bob x 4"):
        _score_board(a, line)
    names = ("Alice", "*", "@a[name=Alice]", "@a", "#nobody")
    written = [{"score": {"name": name, "objective": "x"}} for name in names]

    def takes(c: Client) -> None:
        """The book, written and not resolved, in the first slot of the hotbar."""
        pages = b"".join(mc.nbt(page) + b"\x00" for page in written)
        give_stack(c, 36, "kWrittenBook", {"kWrittenBookContent": mc.mc_str("T") + b"\x00" + mc.mc_str("Who") + varint(0) + varint(len(written)) + pages + b"\x00"})
        hold(c, 0)
        _pass(c)

    def pages(stack) -> list:
        book = stack[2]["kWrittenBookContent"]
        assert book["resolved"] is True, book
        return [text for text, _ in book["pages"]]
    for c, seq, want in ((a, 1, ["3", "3", "3", written[3], ""]), (b, 1, ["3", "4", written[2], written[3], ""])):
        takes(c)
        use(c, seq, 0.0, 0.0)
        _pass(c)
        assert c.books_opened == [0] and pages(c.slots[36]) == want, c.slots[36]
    run_command(a, "setblock 8 -60 11 lectern")
    takes(b)
    for seq in (2, 3):                                          # laid on it, and its screen
        click(b, (8, -60, 11), 2, seq=seq, cursor=(0.5, 0.5, 0.0))
        _pass(b)
    assert b.window and b.window["type"] == "kLectern", b.window
    assert pages(b.window["slots"][0]) == ["3", "4", "3", written[3], ""], b.window


@test()
def scoreboard_of_who_is_gone(srv: Server):
    """Who is no player has its scores by its UUID, and they go with it. A player's stay when it leaves."""
    a, b = _board_start(srv, "Alice", "Bob")
    _score_board(a, "objectives add x dummy")
    _score_board(a, "objectives setdisplay sidebar x")
    run_command(a, 'summon pig 8 -60 12 {Tags:["p"],NoAI:1b,UUID:[I;1,2,3,4]}')
    run_command(a, 'summon armor_stand 8 -60 14 {Tags:["p"]}')
    said = _score_board(a, "players set @e[tag=p] x 1")
    assert said == [tr("commands.scoreboard.players.set.success.multiple", _shown_objective("x"), 2, 1)], said
    pig = "00000001-0000-0002-0000-000300000004"
    assert len(a.scores) == 2 and _value(a, pig, "x") == 1, a.scores
    said = _score_board(a, f"players get {pig} x")[0]
    assert said["with"][0]["translate"] == "entity.minecraft.pig" and said["with"][0]["hover_event"] == {"action": "show_text", "value": pig}, said
    # ---- a search in no order that wants one looks on past who has not the score
    _score_board(a, "players set @e[type=armor_stand] x 5")
    for n, kind in ((1, "pig"), (5, "armor_stand")):
        said = _score_board(a, f"players get @e[tag=p,scores={{x={n}}},limit=1] x")
        assert said[0]["translate"] == "commands.scoreboard.players.get.success" and said[0]["with"][1] == n, (kind, said)
    _score_board(a, "players set Bob x 2")
    b.close()
    pass_ticks((a,), lambda got: any(name == "player_info_remove" for _, name, _ in got))
    run_command(a, "kill @e[tag=p]")
    pass_ticks((a,), lambda got: len(a.scores) == 1)
    assert _value(a, "Bob", "x") == 2 and _score_board(a, "players list") == [tr("commands.scoreboard.players.list.success", 1, "Bob")], a.scores
    # ---- what goes by itself: an item that is picked up, an arrow whose time is over
    run_command(a, 'summon item 8.5 -60 8.5 {Item:{id:"minecraft:stone"},PickupDelay:60,Tags:["i"]}')
    run_command(a, 'summon arrow 8.5 -58 14.5 {Tags:["i"],life:1100s,pickup:0b}')
    said = _score_board(a, "players set @e[tag=i] x 1")
    assert said == [tr("commands.scoreboard.players.set.success.multiple", _shown_objective("x"), 2, 1)] and len(a.scores) == 3, (said, a.scores)
    pass_ticks((a,), lambda got: len(a.scores) == 1, ticks=600)
    assert _value(a, "Bob", "x") == 2, a.scores


@test(chunk_unload_seconds=1)
def scoreboard_of_who_is_away(srv: Server):
    """Who is not there for a while is not gone: a mob whose chunk is put away, and one that is sent to another dimension, keep the
    scores they have by their UUID; they go when it dies."""
    a, b = _board_start(srv, "Alice", "Bob")
    _score_board(a, "objectives add x dummy")
    _score_board(a, "objectives setdisplay sidebar x")
    pig, here = "00000001-0000-0002-0000-000300000004", "@e[type=pig,distance=..1000,limit=1]"
    run_command(a, "tp @s 200.5 -60 8.5")
    for _ in range(100):                                        # (its chunk may not be there yet)
        said = run_command(a, "summon pig 202.5 -60 8.5 {NoAI:1b,NoGravity:1b,PersistenceRequired:1b,UUID:[I;1,2,3,4]}")["said"]
        if said and said[0].get("translate") == "commands.summon.success":
            break
    else:
        raise AssertionError(said)
    _score_board(a, f"players set {here} x 5")
    assert _value(a, pig, "x") == 5, a.scores
    # ---- its chunk is put away, and comes back
    nobody = [failure(tr("argument.entity.notfound.entity"))]
    run_command(a, "tp @s 8.5 -60 8.5")
    for there in (False, True):
        for _ in range(400):
            if (run_command(a, f"data get entity {here} Air")["said"] != nobody) == there:
                break
        else:
            raise AssertionError(f"it is {'not ' if there else ''}there yet")
        _pass(a, b)
        assert _value(a, pig, "x") == _value(b, pig, "x") == 5, (there, a.scores, b.scores)
        if not there:
            run_command(a, "tp @s 200.5 -60 8.5")
    # ---- it goes to where Bob is
    b.order = []
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
    crossed(b, said=False)
    b.send("player_loaded")
    _pass(a, b)
    a.mark_chat_read()
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp @e[type=pig] 10.5 70 8.5"))
    pass_ticks((a, b), lambda got: of_type(b, "kPig") and not of_type(a, "kPig"))
    _pass(a, b)
    assert _value(a, pig, "x") == _value(b, pig, "x") == 5, (a.scores, b.scores)
    a.send("chat_command", mc.mc_str("kill @e[type=pig]"))
    pass_ticks((a, b), lambda got: not a.scores and not b.scores)
