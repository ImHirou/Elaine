# SPDX-License-Identifier: GPL-3.0-or-later
# Teams: /team, and what follows from being of one (docs/conventions/records.md, "Teams"; src/server/records/teams.cpp,
# src/server/commands/team.cpp). What its arguments are read as, and what two rules make of a push, is
# tests/unit/records/teams_test.cpp's; the same lines are compared with a vanilla server by tools/vanilla/record_steps/teams.py.
# What a client is told of a team - its packets - is the test client's own (`Client.teams`, `Client.score_packets`).


def _teams_start(srv: Server, *names: str, frozen: bool = False) -> list:
    """These join; the first is an operator."""
    clients = [srv.client() for _ in names]
    for c, name in zip(clients, names):
        join(c, name)
    for i, c in enumerate(clients):
        skip_tab_updates(c, len(names) - 1 - i)
    for c in clients:
        c.send("player_loaded")
    settle(*clients)
    make_op(srv, clients[0], names[0])
    if frozen:
        assert run_command(clients[0], "tick freeze")["said"] == [tr("commands.tick.status.frozen")]
        settle(*clients)
    return clients


def _teams_of(name: str, title=None, color: str | None = None) -> dict:
    """PlayerTeam.getFormattedDisplayName: "[Reds]"; its name where it is pointed at."""
    title = {"text": name if title is None else title} if title is None or isinstance(title, str) else dict(title)
    out = tr("chat.square_brackets", {**title, "insertion": name, "hover_event": {"action": "show_text", "value": name}})
    return out | ({"color": color} if color else {})


def _teams_member(name: str, prefix="", suffix="", color: str | None = None) -> dict:
    """Player.getDisplayName of one who is of a team (PlayerTeam.formatNameForTeam)."""
    out = {key: v for key, v in player_name(name).items() if key != "text"} | {"text": "", "extra": [prefix, name, suffix]}
    return out | ({"color": color} if color else {})


def _teams_holder(shown: dict, name: str) -> dict:
    """ScoreHolder.getFeedbackDisplayName: ...with the name it has on the scoreboard where it is pointed at."""
    return shown | {"hover_event": {"action": "show_text", "value": name}}


def _teams_uuid(e) -> str:
    return "-".join((e.uuid[:8], e.uuid[8:12], e.uuid[12:16], e.uuid[16:20], e.uuid[20:]))


def _team(a: Client, line: str) -> dict:
    """The one answer to `/team <line>` - which comes some loops later where it names somebody who may be in another dimension."""
    (said,) = reaches(a, "team " + line)
    a.mark_chat_read()
    return said


def _teams_all(a: Client, *lines: str) -> None:
    """Each of these lines of /team does something."""
    for line in lines:
        got = _team(a, line)
        assert got.get("translate", "").startswith("commands.team.") and got.get("color") != "red", (line, got)


@test()
def teams_are_made_changed_and_taken_away(srv: Server):
    """/team add, list, modify, remove (TeamCommand): what each answers - a value that is that already is an error - and what
    everybody is told of it, whoever joins later the whole of it."""
    a, b = _teams_start(srv, "Alice", "Bob")
    assert _team(a, "list") == tr("commands.team.list.teams.empty")
    assert _team(a, "add reds") == tr("commands.team.add.success", _teams_of("reds"))
    as_made = {"title": "reds", "prefix": "", "suffix": "", "color": None, "friendly_fire": True, "see_invisibles": True,
               "name_tags": "always", "death_messages": None, "collision": "always", "members": set()}
    settle(b)
    assert a.teams == b.teams == {"reds": as_made}, (a.teams, b.teams)
    assert _team(a, "add reds") == failure(tr("commands.team.add.duplicate"))
    # With a name to be shown by: two changes, two packets.
    mark = len(b.score_packets)
    assert _team(a, 'add blues {text:"The Blues",italic:true}') == \
        tr("commands.team.add.success", _teams_of("blues", {"text": "The Blues", "italic": mc.Byte(1)}))
    settle(b)
    assert [(name, p["method"]) for name, p in b.score_packets[mark:]] == [("set_player_team", "add"), ("set_player_team", "change")]
    assert b.teams["blues"]["title"] == {"text": "The Blues", "italic": mc.Byte(1)}, b.teams
    got = _team(a, "list")
    assert got["translate"] == "commands.team.list.teams.success" and got["with"][0] == 2, got
    listed = [x for x in got["with"][1]["extra"] if x != {"text": ", ", "color": "gray"}]
    assert sorted(x["with"][0]["insertion"] for x in listed) == ["blues", "reds"], got

    assert _team(a, "list nobody") == failure(tr("team.notFound", "nobody"))
    assert _team(a, "modify nobody color red") == failure(tr("team.notFound", "nobody"))
    said = run_command(a, "team modify reds color crimson")["said"]
    assert said == [failure(tr("argument.color.invalid", "crimson")), here("team modify reds color crimson", 30)], said

    # ---- each option: done, and done already
    reds = lambda title=None, color=None: _teams_of("reds", title, color)      # noqa: E731
    option = "commands.team.option."
    assert _team(a, 'modify reds displayName "Reds"') == tr(option + "name.success", reds("Reds"))
    assert _team(a, 'modify reds displayName "Reds"') == failure(tr(option + "name.unchanged"))
    assert _team(a, "modify reds color reset") == failure(tr(option + "color.unchanged"))
    assert _team(a, "modify reds color dark_red") == tr(option + "color.success", reds("Reds", "dark_red"), "dark_red")
    assert _team(a, "modify reds color dark_red") == failure(tr(option + "color.unchanged"))
    now = reds("Reds", "dark_red")
    for word, key in (("friendlyFire", "friendlyfire"), ("seeFriendlyInvisibles", "seeFriendlyInvisibles")):
        assert _team(a, f"modify reds {word} true") == failure(tr(f"{option}{key}.alreadyEnabled"))
        assert _team(a, f"modify reds {word} false") == tr(f"{option}{key}.disabled", now)
        assert _team(a, f"modify reds {word} false") == failure(tr(f"{option}{key}.alreadyDisabled"))
    for word in ("nametagVisibility", "deathMessageVisibility", "collisionRule"):
        kind, values = ("collision", ("never", "pushOwnTeam", "pushOtherTeams")) if word == "collisionRule" else \
            ("visibility", ("never", "hideForOtherTeams", "hideForOwnTeam"))
        assert _team(a, f"modify reds {word} always") == failure(tr(f"{option}{word}.unchanged"))
        for value in values:
            assert _team(a, f"modify reds {word} {value}") == tr(f"{option}{word}.success", now, tr(f"team.{kind}.{value}"))
        assert _team(a, f"modify reds {word} {values[-1]}") == failure(tr(f"{option}{word}.unchanged"))
    # (What goes before a name and behind it is said as it was given, and is done again as often as it is asked for.)
    for _ in range(2):
        assert _team(a, 'modify reds prefix {text:"[R] ",color:"red"}') == tr(option + "prefix.success", {"text": "[R] ", "color": "red"})
        assert _team(a, 'modify reds suffix " !"') == tr(option + "suffix.success", " !")
    settle(b)
    want = {"title": "Reds", "prefix": {"text": "[R] ", "color": "red"}, "suffix": " !", "color": "dark_red", "friendly_fire": False,
            "see_invisibles": False, "name_tags": "hideForOwnTeam", "death_messages": None, "collision": "pushOtherTeams", "members": set()}
    assert a.teams["reds"] == b.teams["reds"] == want, (a.teams["reds"], b.teams["reds"])
    c = srv.client()
    join(c, "Carol")
    for other in (a, b):
        skip_tab_updates(other, 1)
    settle(a, b, c)
    a.mark_chat_read()
    assert c.teams == b.teams, (c.teams, b.teams)
    # A text that is too large for a line is refused, and changes nothing.
    big = _team(a, 'modify reds suffix "' + "x" * 5000 + '"')
    assert big["color"] == "red" and a.teams["reds"] == want, big

    assert _team(a, "modify reds color reset") == tr(option + "color.clear.success", reds("Reds"))
    assert _team(a, "remove reds") == tr("commands.team.remove.success", reds("Reds"))
    assert _team(a, "remove reds") == failure(tr("team.notFound", "reds"))
    settle(b, c)
    assert set(a.teams) == set(b.teams) == set(c.teams) == {"blues"}
    # Who is no operator has no such command.
    assert run_command(b, "team list")["said"][0] == failure(tr("command.unknown.command"))


@test()
def teams_take_members_and_let_them_go(srv: Server):
    """/team join, leave, empty, list <team>: players, entities by a selector, any name at all; who joins one is out of the one they
    were of; and an entity that is no more is of none (Scoreboard.entityRemoved)."""
    a, b = _teams_start(srv, "Alice", "Bob", frozen=True)
    x, y, z = SPAWN
    _teams_all(a, "add reds", "modify reds color red", "add blues")
    reds, blues = _teams_of("reds", color="red"), _teams_of("blues")
    joined, left = "commands.team.join.success.", "commands.team.leave.success."
    # Nobody named: whoever says it. The answer names them as they are called by then.
    alice = _teams_holder(_teams_member("Alice", color="red"), "Alice")
    assert _team(a, "join reds") == tr(joined + "single", alice, reds)
    assert _team(a, "join nobody") == failure(tr("team.notFound", "nobody"))
    assert _team(a, "join reds Bob") == tr(joined + "single", _teams_holder(_teams_member("Bob", color="red"), "Bob"), reds)
    settle(b)
    assert a.teams["reds"]["members"] == b.teams["reds"]["members"] == {"Alice", "Bob"}, b.teams
    assert _team(a, "join blues Bob") == tr(joined + "single", _teams_holder(_teams_member("Bob"), "Bob"), blues)
    settle(b)
    assert (b.teams["reds"]["members"], b.teams["blues"]["members"]) == ({"Alice"}, {"Bob"}), b.teams
    # A name that is nobody's, and two cows.
    assert _team(a, "join blues #fake") == tr(joined + "single", "#fake", blues)
    cows = [_mob(a, "kCow", f"summon cow {x + 4 + i * 3} {y} {z} {{{NO_SPEED}}}") for i in range(2)]
    assert _team(a, "join blues @e[type=cow]") == tr(joined + "multiple", 2, blues)
    uuids = {_teams_uuid(cow) for cow in cows}
    settle(b)
    assert a.teams["blues"]["members"] == b.teams["blues"]["members"] == {"Bob", "#fake"} | uuids, b.teams
    got = _team(a, "list blues")
    assert got["translate"] == "commands.team.list.members.success" and got["with"][:2] == [blues, 4], got
    assert [n for n in got["with"][2]["extra"] if n["text"] != ", "] == \
        [{"text": n, "color": "green"} for n in sorted({"Bob", "#fake"} | uuids)], got
    assert _team(a, "join blues @e[type=pig]") == failure(tr("argument.entity.notfound.entity"))

    # One dies: it lies there for twenty ticks, and is of its team until it is gone.
    run_command(a, f"kill {_teams_uuid(cows[0])}")
    step_game(a, 10)
    assert _teams_uuid(cows[0]) in a.teams["blues"]["members"]
    step_game(a, 14)
    settle(b)
    assert a.teams["blues"]["members"] == b.teams["blues"]["members"] == {"Bob", "#fake", _teams_uuid(cows[1])}, b.teams
    assert _team(a, "list reds") == tr("commands.team.list.members.success", reds, 1, {"text": "Alice", "color": "green"})

    # And out of it.
    assert _team(a, "leave Bob") == tr(left + "single", _teams_holder(player_name("Bob"), "Bob"))
    assert _team(a, "leave Bob") == tr(left + "multiple", 0)
    assert _team(a, "empty blues") == tr("commands.team.empty.success", 2, blues)
    assert _team(a, "empty blues") == failure(tr("commands.team.empty.unchanged"))
    assert _team(a, "list blues") == tr("commands.team.list.members.empty", blues)
    settle(b)
    assert (b.teams["reds"]["members"], b.teams["blues"]["members"]) == ({"Alice"}, set()), b.teams
    # A team that goes lets its members go, and one who comes back is of the team they were of.
    b.close()
    a.expect("player_info_remove")
    _teams_all(a, "join blues Bob")
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    settle(a, b)
    assert b.teams["blues"]["members"] == {"Bob"}, b.teams
    _teams_all(a, "remove blues")
    settle(b)
    assert list(b.teams) == ["reds"] and _team(a, "leave Bob") == tr(left + "multiple", 0)


@test()
def teams_show_in_every_name(srv: Server):
    """PlayerTeam.formatNameForTeam: what goes before a name and behind it, and the colour, wherever somebody is named - who comes and
    goes, chat, /say, /me, /msg, /list, what a command answers, a mob's name -, and in a selector's `name=` not."""
    a, b = _teams_start(srv, "Alice", "Bob")
    plain_bob = player_name("Bob")
    _teams_all(a, "add reds", "modify reds color gold", 'modify reds prefix {text:"<",color:"red"}', 'modify reds suffix ">"')
    settle(a, b)

    def names(who: Client, *lines: str) -> list:
        """What all of them read of these lines: names, and components by their names' order."""
        marks = [len(c.chat) for c in (a, b)]
        for line in lines:
            who.send("chat_command", mc.mc_str(line))
        settle(a, b)
        return [c.chat[m:] for c, m in zip((a, b), marks)]

    def named(line: str, of: Client = None) -> dict:
        """...the name of whoever a message was from, of one that is nobody's words (`disguised_chat`)."""
        ((kind, said, *_),), _ = names(b if of is None else of, line)
        assert kind == "disguised", (kind, said)
        return said["name"]

    assert named("me waves") == plain_bob
    _teams_all(a, "join reds Bob")
    settle(b)
    bob = _teams_member("Bob", {"text": "<", "color": "red"}, ">", "gold")
    assert named("me waves") == bob
    # His own words, in chat.
    mark = len(a.chat)
    b.send("chat", chat_body("hello"))
    settle(a, b)
    (said,) = spoken(a, mark)
    assert said[0] == "player" and said[1]["name"] == bob, said
    # Whom one whispers to: it is he who is named to her, and she to him.
    to_her, to_him = names(a, "msg Bob psst")
    assert to_her[0][1]["target"] == bob and to_him[0][1]["name"] == player_name("Alice"), (to_her, to_him)
    listed = said_one(a, "list")
    assert listed == tr("commands.list.players", 2, 500, {"text": "", "extra": [player_name("Alice"), {"text": ", ", "color": "gray"}, bob]})
    assert said_one(a, "give Bob stone") == tr("commands.give.success.single", 1, item_name("stone", block=True), bob)
    # A mob's: its custom name, or its type's.
    x, y, z = SPAWN
    cow = _mob(a, "kCow", f'summon cow {x + 3} {y} {z} {{{NO_SPEED},Team:"reds"}}')
    its = entity_name(cow, "entity.minecraft.cow", "minecraft:cow")
    its = {key: v for key, v in its.items() if key != "translate"} | \
        {"text": "", "color": "gold", "extra": [{"text": "<", "color": "red"}, tr("entity.minecraft.cow"), ">"]}
    assert said_one(a, "rotate @e[type=cow,limit=1] 0 0") == tr("commands.rotate.success", its)
    assert said_one(a, 'rotate @e[name=Cow,limit=1] 0 0') == tr("commands.rotate.success", its)
    assert said_one(a, 'rotate @e[name="<Cow>",limit=1] 0 0') == failure(tr("argument.entity.notfound.entity"))
    # Who goes and who comes.
    mark = len(a.chat)
    b.close()
    a.expect("player_info_remove")
    b = srv.client()
    join(b, "Bob")
    a.expect("player_info_update")
    settle(a, b)
    said = [e[1] for e in a.chat[mark:] if e[0] == "system"]
    assert said == [{"translate": f"multiplayer.player.{what}", "with": [bob], "color": "yellow"} for what in ("left", "joined")], said
    log = srv.read_log()
    assert "<Bob> joined the game" in log and "<Bob> left the game" in log, log[-800:]


@test(gamemode="survival")
def teams_spare_their_own(srv: Server):
    """Entity.doTeamsAllowDamage, and ServerPlayer.canHarmPlayer with it: with friendlyFire off no member hurts another - by hand, by an
    arrow, which goes on its way, by a blast, which throws them all the same - and whoever is of no team, or of another, is hurt as
    ever."""
    a, b, c = _teams_start(srv, "Alice", "Bob", "Carol")
    ids = {name: cl.entity_id for name, cl in (("Alice", a), ("Bob", b), ("Carol", c))}
    x, y, z = SPAWN
    b.send("move_player_pos", struct.pack(">dddB", x + 2, y, z, 1))
    c.send("move_player_pos", struct.pack(">dddB", x, y, z + 2, 1))
    settle(a, b, c, ticks=64)       # (whoever has just come cannot be hurt for a while)
    _teams_all(a, "add reds", "add blues", "join reds Alice", "join reds Bob", "join blues Carol")

    def struck(target: str) -> bool:
        """Alice's left button on them, rested: is it a hit? (damage_event tells everybody.)"""
        settle(a, b, c, ticks=30)
        mark = len(a.damage_events)
        a.send_together(("attack", varint(ids[target])), ("punch",))
        settle(a, b, c, ticks=4)
        return any(e[0] == ids[target] for e in a.damage_events[mark:])

    def hurt_by_her(target: str) -> dict:
        settle(a, b, c, ticks=12)
        return said_one(a, f"damage {target} 0.5 minecraft:player_attack by Alice")

    for spares in (False, True, False):
        if spares:
            _teams_all(a, "modify reds friendlyFire false")
        assert struck("Bob") != spares and struck("Carol"), spares
        got = hurt_by_her("Bob")
        assert (got == failure(tr("commands.damage.invulnerable"))) == spares, (spares, got)
        assert hurt_by_her("Carol")["translate"] == "commands.damage.success"
        if spares:
            # What is nobody's hurts a member as ever; and she herself is no friend of what she does to herself.
            assert said_one(a, "damage Bob 0.5 minecraft:generic")["translate"] == "commands.damage.success"
            settle(a, b, c, ticks=12)
            assert hurt_by_her("Alice") == failure(tr("commands.damage.invulnerable"))
            # (Of no team any more, though the team has its rule.)
            _teams_all(a, "leave Bob")
            assert hurt_by_her("Bob")["translate"] == "commands.damage.success"
            _teams_all(a, "join reds Bob", "modify reds friendlyFire true")

    # ---- an arrow of hers, from behind him: through him, or into him. (Which she is told by a sound of her own: a game_event.)
    a.ignore = a.ignore | {"game_event"}
    owner = "Owner:[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid("Alice")))
    for spares in (True, False):
        run_command(a, f"team modify reds friendlyFire {str(not spares).lower()}")
        run_command(a, "effect give @a minecraft:instant_health 1 5")
        settle(a, b, c, ticks=12)
        mark = len(a.damage_events)
        run_command(a, f"summon arrow {x + 5} {y + 1.2} {z} {{NoGravity:1b,Motion:[-1.0d,0.0d,0.0d],{owner}}}")
        settle(a, b, c, ticks=12)
        assert any(e[0] == ids["Bob"] for e in a.damage_events[mark:]) != spares, (spares, a.damage_events[mark:])
        run_command(a, "kill @e[type=arrow]")

    # ---- a creeper of theirs that blows up among them
    run_command(a, "gamerule mob_griefing false")
    _teams_all(a, "modify reds friendlyFire false")
    run_command(a, "effect give @a minecraft:resistance 100 3")
    run_command(a, "effect give @a minecraft:instant_health 1 5")
    settle(a, b, c, ticks=12)
    damaged, blown = len(a.damage_events), [len(cl.explosions) for cl in (a, b, c)]
    run_command(a, f'summon creeper {x + 1} {y} {z + 1} {{ignited:1b,Fuse:1s,Team:"reds"}}')
    settle(a, b, c, ticks=10)
    hurt = {e[0] for e in a.damage_events[damaged:]}
    assert ids["Carol"] in hurt and ids["Alice"] not in hurt and ids["Bob"] not in hurt, (ids, a.damage_events[damaged:])
    for cl, had in zip((a, b, c), blown):
        (blast,) = cl.explosions[had:]
        assert blast["knockback"] and any(blast["knockback"]), blast


@test()
def teams_push_as_their_rule_says(srv: Server):
    """EntitySelector.pushableBy: two that stand in one another push each other apart, as far as the collisionRule of each lets them:
    `never` nobody, `pushOtherTeams` those of the other teams not, `pushOwnTeam` its own not - which are the other way about than
    they are called. And a boat takes in who may be pushed by it."""
    a, = _teams_start(srv, "Alice", frozen=True)
    x, y, z = SPAWN
    _teams_all(a, "add reds", "add blues")
    n = 0

    def apart(own: str, other: str, rule: str, of: str = "reds") -> bool:
        """Two cows, a tenth of a block from one another, eight ticks later: have they moved?"""
        nonlocal n
        run_command(a, f"team modify {of} collisionRule {rule}")
        n += 1
        at = z - 4 + n % 5 * 3
        cows = [_mob(a, "kCow", f"summon cow {x + 5 + dx} {y} {at} {{{NO_SPEED},OnGround:1b{team}}}")
                for dx, team in ((0.0, own and f',Team:"{own}"'), (0.1, other and f',Team:"{other}"'))]
        step_game(a, 8)
        far = abs(cows[1].pos[0] - cows[0].pos[0])
        run_command(a, "kill @e[type=cow]")
        step_game(a, 22)
        assert far > 0.3 or far < 0.11, far
        return far > 0.3

    assert apart("reds", "reds", "always")
    for rule, same, others in (("never", False, False), ("pushOtherTeams", True, False), ("pushOwnTeam", False, True), ("always", True, True)):
        assert apart("reds", "reds", rule) == same, rule
        assert apart("reds", "blues", rule) == others, rule
        assert apart("reds", "", rule) == others, rule
        assert apart("", "reds", rule) == others, (rule, "the other's rule counts as much")
        assert apart("", "", rule), rule

    # Two that were kept apart by a rule and have gone to rest push each other when it is another.
    _teams_all(a, "modify reds collisionRule never")
    cows = [_mob(a, "kCow", f'summon cow {x + 5 + dx} {y} {z} {{{NO_SPEED},OnGround:1b,Team:"reds"}}') for dx in (0.0, 0.1)]
    step_game(a, 60)
    assert abs(cows[1].pos[0] - cows[0].pos[0]) < 0.11, (cows[0].pos, cows[1].pos)
    _teams_all(a, "modify reds collisionRule always")
    step_game(a, 10)
    assert abs(cows[1].pos[0] - cows[0].pos[0]) > 0.3, (cows[0].pos, cows[1].pos)
    run_command(a, "kill @e[type=cow]")
    step_game(a, 22)

    # A boat: whom it may not push it does not take in (AbstractBoat.tick).
    for rule, sits in (("never", False), ("always", True)):
        run_command(a, f"team modify reds collisionRule {rule}")
        boat = _mob(a, "kOakBoat", f"summon oak_boat {x + 5} {y} {z}")
        pig = _mob(a, "kPig", f'summon pig {x + 6} {y} {z} {{{NO_SPEED},OnGround:1b,Team:"reds"}}')
        step_game(a, 8)
        assert (boat.passengers == [pig.id]) == sits, (rule, boat.passengers)
        run_command(a, "kill @e[type=!player]")
        step_game(a, 22)


@test()
def teams_mobs_take_no_aim_at_their_own(srv: Server):
    """TargetingConditions.test, TargetGoal.canContinueToUse, HurtByTargetGoal.alertOthers: a mob is after nobody of its team, lets go of
    whom it was after when they are of one, and calls none of whoever hit it. (What a zombie does to somebody of no team is the first
    thing asked.)"""
    a = monster_start(srv)
    x, y, z = SPAWN
    _teams_all(a, "add reds", "add blues", "join reds Alice")
    change_mode(a, "gamemode survival")
    # (A client is told of a mob's goals, not of what gives it a target: Mob.registerDebugValues has the goalSelector alone. Who has one
    # attacks it.)
    after = lambda e: "ZombieAttackGoal" in _running(a, e)      # noqa: E731
    zombies = {team: _mob(a, "kZombie", f"summon zombie {x + 8} {y} {z + dz} {{{NO_SPEED},OnGround:1b{team and f',Team:{team}'}}}")
               for team, dz in (("", -3), ("reds", 0), ("blues", 3))}
    assert _until(a, lambda: after(zombies[""]) and after(zombies["blues"]), 200) is not None, {t: _running(a, e) for t, e in zombies.items()}
    step_game(a, 100)
    assert not after(zombies["reds"]), _running(a, zombies["reds"])
    # It is of her team now: it lets go; and out of it, goes for her.
    _teams_all(a, "join reds @e[type=zombie]")
    assert _until(a, lambda: not any(after(e) for e in zombies.values()), 6) is not None, {t: _running(a, e) for t, e in zombies.items()}
    step_game(a, 60)
    assert not any(after(e) for e in zombies.values())
    _teams_all(a, "leave @e[type=zombie]")
    assert _until(a, lambda: all(after(e) for e in zombies.values()), 400) is not None, {t: _running(a, e) for t, e in zombies.items()}
    run_command(a, "kill @e[type=zombie]")
    step_game(a, 22)

    # Zombified piglins call each other - but none that is of the team of whoever hit one.
    change_mode(a, "gamemode creative")
    hit, friend, other = (_mob(a, "kZombifiedPiglin", f"summon zombified_piglin {x + 6} {y} {z + dz} {{{NO_SPEED},OnGround:1b{more}}}")
                          for dz, more in ((0, ""), (3, ',Team:"reds"'), (-3, "")))
    change_mode(a, "gamemode survival")
    step_game(a, 3)
    run_command(a, f"damage {_teams_uuid(hit)} 1 minecraft:player_attack by Alice")
    assert _until(a, lambda: after(hit) and after(other), 200) is not None, (_running(a, hit), _running(a, other))
    step_game(a, 100)
    assert not after(friend), _running(a, friend)


@test()
def teams_a_shulker_defends_its_own(srv: Server):
    """Shulker.ShulkerDefenseAttackGoal: one that is of a team is after whatever is an Enemy and not of it; one of none is after players
    alone."""
    a = monster_start(srv)
    x, y, z = SPAWN
    _teams_all(a, "add reds")
    # (ShulkerAttackGoal.canUse: it has a target. Which it can have by its defence alone: Alice is in creative.)
    defends = lambda e: "ShulkerAttackGoal" in _running(a, e)      # noqa: E731
    husk = f"summon husk {x + 10} {y} {z + 2} {{{NO_SPEED},OnGround:1b}}"
    _mob(a, "kZombie", f'summon zombie {x + 10} {y} {z - 2} {{{NO_SPEED},OnGround:1b,Team:"reds"}}')
    its = _mob(a, "kShulker", f'summon shulker {x + 6} {y} {z} {{Team:"reds"}}')
    step_game(a, 120)
    assert not defends(its), _running(a, its)
    # A husk that is of no team.
    _mob(a, "kHusk", husk)
    assert _until(a, lambda: defends(its), 200) is not None, _running(a, its)
    assert _until(a, lambda: of_type(a, "kShulkerBullet"), 200) is not None, "it shoots"
    run_command(a, "kill @e[type=!player]")
    step_game(a, 24)
    # One of no team, by itself: a shulker is an Enemy too, and the other would be after it.
    _mob(a, "kHusk", husk)
    alone = _mob(a, "kShulker", f"summon shulker {x + 6} {y} {z}")
    step_game(a, 200)
    assert not defends(alone), _running(a, alone)


@test()
def teams_go_on_to_who_comes_of_a_member(srv: Server):
    """Of a slime that is killed the parts are of its team (ConversionType.SPLIT_ON_DEATH), of a pig that is struck the zombified piglin
    is, and the pig no more (convertCommon); a vex is of its evoker's (EvokerSummonSpellGoal); a tag says what team it joins as it is
    read (`Team`, Entity.load), and one there is none of is said in the log."""
    a = monster_start(srv)
    x, y, z = SPAWN
    _teams_all(a, "add reds")
    members = lambda: a.teams["reds"]["members"]      # noqa: E731
    slime = _mob(a, "kSlime", f'summon slime {x + 5} {y} {z} {{Size:1,NoAI:1b,Team:"reds"}}')
    assert members() == {_teams_uuid(slime)}
    run_command(a, "kill @e[type=slime]")
    step_game(a, 24)
    parts = {_teams_uuid(e) for e in of_type(a, "kSlime").values()}
    assert len(parts) in (2, 3, 4) and members() == parts, (parts, members())
    # (One that is of none leaves parts that are of none.)
    run_command(a, "kill @e[type=slime]")
    step_game(a, 24)
    assert members() == set(), members()
    _mob(a, "kSlime", f"summon slime {x + 5} {y} {z} {{Size:1,NoAI:1b}}")
    run_command(a, "kill @e[type=slime]")
    step_game(a, 24)
    assert len(of_type(a, "kSlime")) in (2, 3, 4) and members() == set(), members()
    run_command(a, "kill @e[type=slime]")
    step_game(a, 24)

    pig = _mob(a, "kPig", f'summon pig {x + 5} {y} {z} {{{NO_SPEED},OnGround:1b,Team:"reds"}}')
    run_command(a, f"summon lightning_bolt {x + 5} {y} {z}")
    assert _until(a, lambda: of_type(a, "kZombifiedPiglin"), 6) is not None and pig.id not in a.entities
    (piglin,) = of_type(a, "kZombifiedPiglin").values()
    assert members() == {_teams_uuid(piglin)}, members()
    run_command(a, "kill @e[type=!player]")
    step_game(a, 24)

    evoker = _mob(a, "kEvoker", f"summon evoker {x + 7} {y} {z} {{{NO_SPEED},Team:\"reds\",{_hurt_by('Alice')}}}")
    change_mode(a, "gamemode survival")
    assert _until(a, lambda: of_type(a, "kVex"), 400) is not None, _running(a, evoker)
    vexes = {_teams_uuid(e) for e in of_type(a, "kVex").values()}
    assert len(vexes) % 3 == 0 and members() == vexes | {_teams_uuid(evoker)}, (vexes, members())
    change_mode(a, "gamemode creative")

    said_one(a, f'summon cow {x} {y} {z + 5} {{Team:"greens"}}')
    srv.wait_log('Unable to add entity to team "greens" (that team probably doesn\'t exist)')
    assert list(a.teams) == ["reds"]


@test()
def teams_and_what_is_somebodys(srv: Server):
    """TamableAnimal.getTeam: a wolf that is of no team of its own is of its owner's - it is shown so, a selector finds it, a mob of the
    team lets it be -, wherever that one is."""
    a, b = _teams_start(srv, "Alice", "Bob")
    x, y, z = SPAWN
    _teams_all(a, "add reds", "modify reds color red", "add blues", "join reds Bob")
    owner = "Owner:[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(mc.offline_uuid("Bob")))
    wolf = _mob(a, "kWolf", f"summon wolf {x + 3} {y} {z} {{{NO_SPEED},Sitting:1b,{owner}}}")
    its = entity_name(wolf, "entity.minecraft.wolf", "minecraft:wolf")
    of_reds = {key: v for key, v in its.items() if key != "translate"} | {"text": "", "color": "red", "extra": ["", tr("entity.minecraft.wolf"), ""]}
    turned = lambda which: reaches(a, f"rotate @e[type=wolf,{which},limit=1] 0 0", (b,))      # noqa: E731
    nobody = [failure(tr("argument.entity.notfound.entity"))]
    assert turned("team=reds") == [tr("commands.rotate.success", of_reds)]
    assert turned("team=!reds") == nobody and turned("team=") == nobody
    # One of its own before its owner's.
    _teams_all(a, "join blues @e[type=wolf]")
    assert turned("team=reds") == nobody and len(turned("team=blues")) == 1 and turned("team=blues") != nobody
    _teams_all(a, "leave @e[type=wolf]")
    # Its owner is in the nether.
    b.order = []
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
    crossed(b, said=False)
    b.send("player_loaded")
    mark = len(a.chat)
    pass_ticks((a, b), lambda got: a.said(mark))
    assert turned("team=reds") == [tr("commands.rotate.success", of_reds)]
    _teams_all(a, "leave Bob")
    assert turned("team=reds") == nobody and turned("team=") == [tr("commands.rotate.success", its)]


@test()
def teams_deaths_are_told_as_they_say(srv: Server):
    """ServerPlayer.die: of whom a deathMessageVisibility there is - everybody, nobody, the team alone, the others alone -, in every
    dimension; the console hears only what everybody does, and the dead read it on their screen whatever it is."""
    a, b, c, d = _teams_start(srv, "Alice", "Bob", "Carol", "Dave")
    everybody = (a, b, c, d)
    _teams_all(a, "add reds", "join reds Bob", "join reds Carol")
    # Carol, of his team, and Dave, of none, are in the nether.
    for c_, name in ((c, "Carol"), (d, "Dave")):
        c_.order = []
        mark = len(a.chat)
        a.send("chat_command", mc.mc_str(f"execute in minecraft:the_nether run tp {name} 8.5 70 8.5"))
        crossed(c_, said=False)
        c_.send("player_loaded")
        pass_ticks(everybody, lambda got: a.said(mark))
    of_reds = _teams_member("Bob")
    died = tr("death.attack.genericKill", of_reds)
    for rule, hear in (("always", (a, b, c, d)), ("never", ()), ("hideForOtherTeams", (c,)), ("hideForOwnTeam", (a, d))):
        run_command(a, f"team modify reds deathMessageVisibility {rule}")
        marks = [len(x.chat) for x in everybody]
        logged = srv.read_log().count("was killed")
        # (Behind it, from the console, a word that everybody hears: what was not said by then is not said.)
        a.send("chat_command", mc.mc_str("kill Bob"))
        pass_ticks(everybody, lambda got: a.said(marks[0]))
        run_command(a, f"say after {rule}")
        pass_ticks(everybody, lambda got: all(any(e[0] != "system" for e in x.chat[m:]) for x, m in zip(everybody, marks)))
        told = [x for x, m in zip(everybody, marks) if died in x.said(m)]
        assert told == list(hear), (rule, [everybody.index(x) for x in told])
        assert b.death_message == died, b.death_message
        assert srv.read_log().count("was killed") - logged == (rule == "always"), rule
        b.ignore = {"player_abilities", "player_info_update"}
        come_back(b)
        b.send("player_loaded")
        settle(a, b)
    # Of no team: everybody, whatever that team's rule is.
    run_command(a, "team modify reds deathMessageVisibility never")
    marks = [len(x.chat) for x in everybody]
    a.send("chat_command", mc.mc_str("kill Alice"))
    pass_ticks(everybody, lambda got: all(tr("death.attack.genericKill", player_name("Alice")) in x.said(m) for x, m in zip(everybody, marks)))


@test()
def teams_speak_across_dimensions(srv: Server):
    """/teammsg (TeamMsgCommand): the words of whoever is of a team, to every member in whichever dimension, and to nobody else; the one
    who says them reads that they were sent. In a player's own words where its client vouches for the line."""
    a, b, c, d = _teams_start(srv, "Alice", "Bob", "Carol", "Dave")
    everybody = (a, b, c, d)
    _teams_all(a, "add reds", 'modify reds displayName "The Reds"', "modify reds color red", "join reds Alice", "join reds Bob", "join reds Carol")
    c.order = []
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Carol 8.5 70 8.5"))
    crossed(c, said=False)
    c.send("player_loaded")
    pass_ticks(everybody, lambda got: a.said(mark))
    team = _teams_of("reds", "The Reds", "red") | {"hover_event": {"action": "show_text", "value": tr("chat.type.team.hover")},
                                                  "click_event": {"action": "suggest_command", "command": "/teammsg "}}
    bob = _teams_member("Bob", color="red")

    def typed(line: str, signed: bool, readers: tuple) -> list:
        marks = [len(x.chat) for x in everybody]
        b.send("chat_command_signed", signed_command(line)) if signed else b.send("chat_command", mc.mc_str(line))
        pass_ticks(everybody, lambda got: all(spoken(x, m) for x, m in zip(everybody, marks) if x in readers))
        pass_ticks(everybody, lambda got: True)
        return [spoken(x, m) for x, m in zip(everybody, marks)]

    def of_him(kind: str) -> tuple:
        what, said = by_player("Bob", "psst", kind, target=team)
        return what, said | {"name": bob}

    into, out = "team_msg_command_incoming", "team_msg_command_outgoing"
    assert typed("teammsg psst", True, (a, b, c)) == [[of_him(into)], [of_him(out)], [of_him(into)], []]
    assert typed("tm psst", False, (a, b, c)) == [[disguised(bob, "psst", into, target=team)], [disguised(bob, "psst", out, target=team)],
                                                  [disguised(bob, "psst", into, target=team)], []]
    # Alone in it: read by who says it. Of none: an error; and the console is no entity.
    _teams_all(a, "leave Alice", "leave Carol")
    settle(b)
    assert typed("teammsg psst", False, (b,)) == [[], [disguised(bob, "psst", out, target=team)], [], []]
    assert run_command(d, "teammsg psst")["said"] == [failure(tr("commands.teammsg.failed.noteam"))]
    srv.console("teammsg psst")
    srv.wait_log("An entity is required to run this command here")


@test()
def teams_are_written_from_every_dimension(srv: Server):
    """There is one scoreboard: a line in the nether joins the team that one in the overworld has made, everybody is told, and `team=`
    asks it in whichever dimension who is meant is."""
    a, b = _teams_start(srv, "Alice", "Bob")
    b.order = []
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Bob 8.5 70 8.5"))
    crossed(b, said=False)
    b.send("player_loaded")
    pass_ticks((a, b), lambda got: a.said(mark))
    _teams_all(a, "add reds", "modify reds color red", "add blues")
    pass_ticks((a, b), lambda got: set(b.teams) == {"reds", "blues"})
    # Bob, by his name and by a selector, from where she is: the answer names him as his new team shows him.
    of_reds = _teams_holder(_teams_member("Bob", color="red"), "Bob")
    assert reaches(a, "team join reds Bob", (b,)) == [tr("commands.team.join.success.single", of_reds, _teams_of("reds", color="red"))]
    pass_ticks((a, b), lambda got: b.teams["reds"]["members"] == {"Bob"} == a.teams["reds"]["members"])
    # ...and a line of the nether's: what the overworld's has written stands, and is written on.
    got = reaches(a, "execute in minecraft:the_nether run team join blues", (b,))
    assert got == [tr("commands.team.join.success.single", _teams_holder(_teams_member("Alice"), "Alice"), _teams_of("blues"))], got
    pass_ticks((a, b), lambda got: b.teams["blues"]["members"] == {"Alice"} == a.teams["blues"]["members"])
    # Whom a selector finds: he is there, she is here.
    stone = item_name("stone", block=True)
    for which, whom in (("team=reds", _teams_member("Bob", color="red")), ("team=!reds", _teams_member("Alice")),
                        ("team=blues", _teams_member("Alice")), ("team=!blues", _teams_member("Bob", color="red"))):
        assert reaches(a, f"give @a[{which}] stone", (b,)) == [tr("commands.give.success.single", 1, stone, whom)], which
    assert reaches(a, "give @a[team=] stone", (b,)) == [failure(tr("argument.entity.notfound.player"))]
    assert reaches(a, "give @a[team=!] stone", (b,)) == [tr("commands.give.success.multiple", 1, stone, 2)]
    assert reaches(a, "give @a[team=greens] stone", (b,)) == [failure(tr("argument.entity.notfound.player"))]
    # Everybody at once, wherever they are.
    assert reaches(a, "team join reds @a", (b,)) == [tr("commands.team.join.success.multiple", 2, _teams_of("reds", color="red"))]
    pass_ticks((a, b), lambda got: b.teams["reds"]["members"] == {"Alice", "Bob"} == a.teams["reds"]["members"])
    assert reaches(a, "team leave @a", (b,)) == [tr("commands.team.leave.success.multiple", 2)]
    pass_ticks((a, b), lambda got: b.teams["reds"]["members"] == set() == a.teams["reds"]["members"])


def _teams_ints(uuid: str) -> str:
    """A UUID as a tag of an owner's has it."""
    return "[I;%d,%d,%d,%d]" % struct.unpack(">iiii", bytes.fromhex(uuid))


@test()
def teams_are_what_they_are_when_something_is_said(srv: Server):
    """TeamMsgCommand asks `getTeam()` as it speaks: in one tick a team is emptied and only she who empties it joins it again, and what she
    says to it then nobody reads who was of it a moment before - in the nether neither, whose game hears of both in one loop."""
    a, b, c = everybody = _teams_start(srv, "Alice", "Bob", "Carol")
    _teams_all(a, "add reds", "join reds Alice", "join reds Bob", "join reds Carol")
    c.order = []
    mark = len(a.chat)
    a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Carol 8.5 70 8.5"))
    crossed(c, said=False)
    c.send("player_loaded")
    pass_ticks(everybody, lambda got: a.said(mark))
    words = lambda who, since: [m["message"] for kind, m in spoken(who, since) if kind == "disguised"]      # noqa: E731
    marks = [len(x.chat) for x in everybody]
    a.send("chat_command", mc.mc_str("teammsg all of you"))
    pass_ticks(everybody, lambda got: all(words(x, m) for x, m in zip(everybody, marks)))
    # (`say` behind it is what everybody reads: whatever was said before it has come by then.) And one who is joined is spoken to at once.
    for lines, theirs in ((("team empty reds", "team join reds", "teammsg me alone"), (["me alone"], [], [])),
                          (("team join reds Carol", "teammsg you too"), (["you too"], [], ["you too"]))):
        marks = [len(x.chat) for x in everybody]
        a.send_together(*(("chat_command", mc.mc_str(line)) for line in (*lines, "say after")))
        pass_ticks(everybody, lambda got: all("after" in words(x, m) for x, m in zip(everybody, marks)))      # noqa: B023
        read = [words(x, m) for x, m in zip(everybody, marks)]
        assert read == [said + ["after"] for said in theirs], (lines, read)


@test(chunk_unload_seconds=1)
def teams_keep_who_goes_and_comes_back(srv: Server):
    """Scoreboard.entityRemoved is for who is gone for good (RemovalReason.shouldDestroy): a cow whose chunk leaves the world, or that is
    sent to the nether and home, is of its team all the while, and again when it is there; when it has died it is of it no more."""
    a = wet_start(srv)
    x, y, z = SPAWN
    _teams_all(a, "add reds", "modify reds color red")
    cow = _mob(a, "kCow", f'summon cow {x + 2} {y} {z} {{NoAI:1b,NoGravity:1b,Team:"reds"}}')
    its = {_teams_uuid(cow)}
    found = lambda: reaches(a, "data get entity @e[type=cow,team=reds,limit=1] Health")[0].get("translate") == "commands.data.entity.query"      # noqa: E731
    assert a.teams["reds"]["members"] == its and found()
    mark = len(a.score_packets)

    run_command(a, f"tp @s 1000.5 {y} {z}")
    a.sync_chunks(2, (62, 0))
    until(a, lambda _: not found(), ticks=1000)
    assert a.teams["reds"]["members"] == its
    run_command(a, f"tp @s {x} {y} {z}")
    a.sync_chunks(2, (0, 0))
    until(a, lambda _: of_type(a, "kCow"), ticks=1000)
    assert found() and a.teams["reds"]["members"] == its

    for where, to in (("the_nether", (10.5, 70.0, 8.5)), ("overworld", (x + 2, y, z))):
        reaches(a, f"execute in minecraft:{where} run tp @e[type=cow] %s %s %s" % to)
        cross_over(a, f"execute in minecraft:{where} run tp @s %s %s %s" % (to[0] - 2, to[1], to[2]))
        a.send("player_loaded")
        pass_ticks((a,), lambda _: of_type(a, "kCow"))
        assert found() and a.teams["reds"]["members"] == its, where
    # (Nobody was told anything of it: it never was out of its team.)
    assert not [p for name, p in a.score_packets[mark:] if name == "set_player_team"], a.score_packets[mark:]
    reaches(a, "kill @e[type=cow]")
    a.mark_chat_read()
    step_game(a, 24)
    assert a.teams["reds"]["members"] == set(), a.teams


@test(gamemode="survival")
def teams_spare_by_who_lit_a_tnt(srv: Server):
    """Explosion.getIndirectSourceEntity: a TNT is its igniter's (PrimedTnt.getOwner), and whom that one may not harm it does not
    (ServerPlayer.canHarmPlayer) - it throws them all the same. What team the TNT itself is of spares nobody: it is discarded, and of none,
    before it explodes (PrimedTnt.tick)."""
    a, b, c = _teams_start(srv, "Alice", "Bob", "Carol")
    ids = [cl.entity_id for cl in (a, b, c)]
    x, y, z = SPAWN
    b.send("move_player_pos", struct.pack(">dddB", x + 3, y, z, 1))
    c.send("move_player_pos", struct.pack(">dddB", x, y, z + 3, 1))
    settle(a, b, c, ticks=64)       # (whoever has just come cannot be hurt for a while)
    run_command(a, "fill 2 -61 2 18 -61 18 obsidian")
    pass_ticks((b, c), lambda got: all(sum(who is cl and name == "section_blocks_update" for who, name, _ in got) == 4 for cl in (b, c)))
    _teams_all(a, "add reds", "add blues", "join reds Alice", "join reds Bob", "join blues Carol", "modify reds friendlyFire false")
    run_command(a, "effect give @a minecraft:resistance 1000 3")

    def blown(more: str) -> set:
        """Whom of the three a TNT between them hurts; it throws them all."""
        run_command(a, "effect give @a minecraft:instant_health 1 5")
        settle(a, b, c, ticks=24)
        damaged, had = len(a.damage_events), [len(cl.explosions) for cl in (a, b, c)]
        run_command(a, f"summon tnt {x + 1} {y} {z + 1} {{fuse:1{more}}}")
        settle(a, b, c, ticks=10)
        for cl, n in zip((a, b, c), had):
            (blast,) = cl.explosions[n:]
            assert blast["knockback"] and any(blast["knockback"]), blast
        return {name for name, eid in zip("ABC", ids) if any(e[0] == eid for e in a.damage_events[damaged:])}

    hers = f",owner:{_teams_ints(mc.offline_uuid('Alice'))}"
    assert blown("") == {"A", "B", "C"}
    assert blown(hers) == {"C"}
    assert blown(',Team:"reds"') == {"A", "B", "C"}
    _teams_all(a, "modify reds friendlyFire true")
    assert blown(hers) == {"A", "B", "C"}


@test()
def teams_wake_who_is_tame(srv: Server):
    """TamableAnimal.getTeam, in EntitySelector.pushableBy: two wolves of one owner whose team lets nobody push stand in one another, and go
    apart when its rule is another - or when their owner leaves it -, though they are of no team of their own and have gone to rest."""
    a, b = _teams_start(srv, "Alice", "Bob", frozen=True)
    x, y, z = SPAWN
    _teams_all(a, "add reds", "join reds Bob")
    for line in ("modify reds collisionRule always", "leave Bob"):
        run_command(a, "team modify reds collisionRule never")
        wolves = [_mob(a, "kWolf", f"summon wolf {x + 4 + dx} {y} {z} {{{NO_SPEED},OnGround:1b,Sitting:1b,Owner:{_teams_ints(mc.offline_uuid('Bob'))}}}")
                  for dx in (0.0, 0.1)]
        apart = lambda: abs(wolves[1].pos[0] - wolves[0].pos[0])      # noqa: B023, E731
        step_game(a, 60)
        assert apart() < 0.11, (line, apart())
        _teams_all(a, line)
        step_game(a, 10)
        assert apart() > 0.3, (line, apart())
        run_command(a, "kill @e[type=wolf]")
        step_game(a, 22)


@test()
def teams_mobs_hurt_none_of_their_own(srv: Server):
    """What the classes ask that hurt whoever is near: an evoker's fangs pass by who is of its team, whatever the team's rules are
    (EvokerFangs.dealDamageTo: isAlliedTo), a pufferfish and a slime by whom their team does not let them hurt (doTeamsAllowDamage)."""
    a = monster_start(srv)
    x, y, z = SPAWN
    _teams_all(a, "add reds", "join reds Alice")
    health = lambda tag: float(_entity_tag(a, f"@e[tag={tag},limit=1]", "Health").rstrip("f"))      # noqa: E731

    at = f"{x + 5} {y} {z}"
    evoker = _mob(a, "kEvoker", f'summon evoker {x + 5} {y} {z + 4} {{NoAI:1b,Team:"reds"}}')
    for tag, more in (("mate", ',Team:"reds"'), ("other", "")):
        run_command(a, f"summon cow {at} {{NoAI:1b,Tags:[{tag}]{more}}}")
    run_command(a, f"summon evoker_fangs {at} {{Warmup:0,Owner:{_teams_ints(evoker.uuid)}}}")
    step_game(a, 12)
    assert (health("mate"), health("other")) == (10.0, 4.0), (health("mate"), health("other"))
    run_command(a, "kill @e[type=!player]")
    step_game(a, 24)

    for spares in (True, False):
        run_command(a, f"team modify reds friendlyFire {str(not spares).lower()}")
        for tag, dx, more in (("mate", -0.9, ',Team:"reds"'), ("other", 0.9, "")):
            run_command(a, f"summon pig {x + 6 + dx} {y} {z} {{{NO_SPEED},Tags:[{tag}]{more}}}")
        run_command(a, f'summon pufferfish {x + 6} {y} {z} {{NoAI:1b,PuffState:1,Team:"reds"}}')
        step_game(a, 1)
        assert (health("mate"), health("other")) == (10.0 if spares else 8.0, 8.0), (spares, health("mate"), health("other"))
        run_command(a, "kill @e[type=!player]")
        step_game(a, 24)

    # (Who plays ticks on in a game that stands, and touches what is there: no ticks are counted.)
    run_command(a, "attribute @s minecraft:max_health base set 1000")
    run_command(a, "effect give @s minecraft:instant_health 1 9")
    change_mode(a, "gamemode survival")
    step_game(a, 60)
    for spares in (True, False):
        run_command(a, f"team modify reds friendlyFire {str(not spares).lower()}")
        mark = len(a.damage_events)
        slime = _cube(a, "slime", (x + 0.3 + 0.26 * 2 + 0.4, y, z), f'Size:1,{NO_SPEED},Team:"reds"')
        step_game(a, 31)
        hits = [e for e in a.damage_events[mark:] if e[2] == slime.id]
        _cubes_gone(a)
        assert (not hits) == spares, (spares, hits)


@test(gamemode="survival")
def teams_a_sweep_spares_a_friend(srv: Server):
    """Player.doSweepAttack: "!isAlliedTo(nearby)": what is of his team is not hurt by the sweep of his sword, whatever its rules are; what
    is not is."""
    a, b, ida, idb, pig = fight_start(srv, "iron_sword")
    _teams_all(a, "add reds", "join reds Bob")
    for tag, dx, more in (("mate", 0.9, ',Team:"reds"'), ("other", -0.9, "")):
        srv.console(f"summon cow {PIG_AT[0] + dx} {PIG_AT[1]} {PIG_AT[2]} {{{NO_SPEED},OnGround:1b,Tags:[{tag}]{more}}}")
    settle(a, b, ticks=6)
    again(srv, a, b, 0)
    strike(srv, a, b, pig)
    lost = {tag: 10.0 - float(_entity_tag(a, f"@e[tag={tag},limit=1]", "Health").rstrip("f")) for tag in ("mate", "other")}
    assert lost == {"mate": 0.0, "other": 1.0}, lost
