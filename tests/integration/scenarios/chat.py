# SPDX-License-Identifier: GPL-3.0-or-later
# Secure chat (docs/conventions/chat.md): who has a key that Mojang signed signs what it says, the server checks it and says it with that
# signature, and every client checks it again - which the test client does as a vanilla one (`Client.signed`: what it knows of everybody's
# sessions, the signatures it has by number, what it thinks of each line). Offline chat, where nobody has a key, is run.py's (`chat`,
# `chat_commands`); keys, the chain and the lists of numbers by themselves are tests/unit/commands/chat_session_test.cpp's.
import base64
import contextlib


class _ChatMojang(MockSessionServer):
    """...and api.minecraftservices.com, which is asked for the keys that players' keys are signed with. `answer`: what it says, if
    not those."""

    def __init__(self, answer: tuple | None = None):
        super().__init__()
        self.key, self.asked = mc.RsaKey.of("Mojang"), 0
        outer, handler = self, self.httpd.RequestHandlerClass
        session = handler.do_GET

        def do_GET(h):
            if h.path != "/publickeys":
                return session(h)
            outer.asked += 1
            other = base64.b64encode(mc.RsaKey.of("another of Mojang's").spki).decode()
            status, body = answer or (200, {"profilePropertyKeys": [{"publicKey": other}], "playerCertificateKeys": [
                {"publicKey": other}, {"publicKey": base64.b64encode(outer.key.spki).decode()}]})
            body = body.encode() if isinstance(body, str) else json.dumps(body).encode()
            h.send_response(status)
            h.send_header("Content-Length", str(len(body)))
            h.end_headers()
            h.wfile.write(body)
        handler.do_GET = do_GET


@contextlib.contextmanager
def _chat_online(answer: tuple | None = None, **args):
    """A server in online mode where one may say as much as one likes, and Mojang."""
    mock = _ChatMojang(answer)
    srv = Server(EXE, **{"online_mode": "true", "session_server": mock.url, "services_server": mock.url, "chat_spam_threshold_seconds": 0,
                         "command_spam_threshold_seconds": 0, **args})
    try:
        yield srv, mock
    finally:
        code = srv.stop()
        mock.stop()
    assert code == 0, f"server exit code {code}\n{srv.read_log()}"


def _chat_join(srv: Server, mock: _ChatMojang, *names: str, keys: bool = True, **how) -> list:
    """These join, each with a key of its own if `keys`: their sessions are told to everybody."""
    out = []
    for name in names:
        c = srv.client()
        out.append(c)
        _chat_joins(c, mock, name, keys, **how)
    settle(*out)
    return out


def _chat_joins(c: Client, mock: _ChatMojang, name: str, keys: bool = True, **how) -> None:
    c.signed.mojang = mock.key
    j = join(c, name, **{"online": True, **how})
    c.uuid, c.secure = j["profile"]["uuid"], j["login"]["secure_chat"]
    c.signed.enforced = c.secure
    c.ignore = {"player_info_update", "player_info_remove"}
    c.send("player_loaded")
    if keys:
        c.begin_chat_session(c.uuid, mock.key, mc.RsaKey.of(name))


def _chat_heard(c: Client) -> list:
    """What its chat shows of what players said, and what was said for one: who, the text - or what is shown instead of it -, and what
    the client thinks of it ("secure", "not secure", "error": it shows neither text nor name; "nobody's")."""
    trust, out = iter(c.signed.trust), []
    for kind, m in ((e[0], e[1]) for e in c.chat if e[0] != "system"):
        if kind == "player":
            out.append((m["name"]["text"], m["content"] if m["unsigned"] is None else m["unsigned"], next(trust)))
        else:
            out.append((m["name"]["text"], m["message"], "nobody's"))
    return out


def _chat_new(*clients: Client) -> list:
    """...of each of these, since it was last asked; four ticks later, whatever else they bring (a portal lights what is about it)."""
    hears(4, *clients)
    out = []
    for c in clients:
        heard = _chat_heard(c)
        out.append(heard[getattr(c, "chat_read", 0):])
        c.chat_read = len(heard)
    return out


def _chat_told(c: Client, key: str) -> None:
    """The last thing the server itself said to it: this, in red, as the jar has it (handleMessageDecodeFailure)."""
    last = [e[1] for e in c.chat if e[0] == "system"][-1]
    assert last == {**tr(key), "color": "red"}, last


def _chat_put_out(c: Client):
    """The reason it is disconnected with, after whatever it was still to read."""
    while True:
        name, r = c.recv()
        if name == "disconnect":
            why = r.nbt()
            c.expect_closed()
            return why


@test()
def chat_is_signed():
    """Everybody has a key: what each says comes to all with its signature, and every client finds it right - its sender's session, its
    place in the chain, what its sender had seen, told in each reader's own numbers. Who joins later is told the sessions there are. The
    server says that it enforces this, to a list of servers too."""
    with _chat_online() as (srv, mock):
        a, b, c = _chat_join(srv, mock, "Alice", "Bob", "Carol")
        assert (a.secure, b.secure, c.secure) == (True, True, True) and mock.asked == 1
        assert set(a.signed.sessions) == set(c.signed.sessions) == {a.uuid, b.uuid, c.uuid}
        for n in range(30):     # (Carol only listens)
            who, name = ((a, "Alice"), (b, "Bob"))[n * n % 3]
            who.say(f"line {n}")
            assert _chat_new(a, b, c) == [[(name, f"line {n}", "secure")]] * 3, n
        # Who said the last had seen twenty, and each of those is a number to who reads it.
        last = [e[1] for e in b.chat if e[0] == "player"][-1]
        assert len(last["last_seen"]) == 20 and all(isinstance(s, int) for s in last["last_seen"]), last["last_seen"]
        log = srv.read_log()
        assert "<Bob> line 1\n" in log and "[Not Secure] <" not in log, log[-800:]

        # Dave has no numbers yet: what the others had seen comes to him in full, and is a number the next time.
        d, = _chat_join(srv, mock, "Dave")
        settle(a)       # (she was told of him, and has not read it yet)
        assert set(d.signed.sessions) == {a.uuid, b.uuid, c.uuid, d.uuid} == set(a.signed.sessions)
        b.say("hello Dave")
        assert _chat_new(a, d) == [[("Bob", "hello Dave", "secure")]] * 2
        first = [e[1] for e in d.chat if e[0] == "player"][-1]
        assert all(isinstance(s, bytes) for s in first["last_seen"]) and len(first["last_seen"]) == 20
        d.say("hello")
        assert _chat_new(a, b, c, d) == [[("Bob", "hello Dave", "secure")] * (who in (b, c)) + [("Dave", "hello", "secure")]
                                         for who in (a, b, c, d)]
        # Carol has been sent more than sixty-four since: her client says so by itself (chat_ack), and what she says is in step.
        for n in range(8):
            for who in (a, b):
                for _ in range(5):
                    who.say("on")
                assert [t for _, _, t in _chat_new(c)[0]] == ["secure"] * 5
        c.say("off")
        assert _chat_new(a, b, c, d)[2] == [("Carol", "off", "secure")]
        assert "error" not in a.signed.trust + b.signed.trust + d.signed.trust

        p = srv.client()
        p.handshake(1)
        p.send("status_request")
        assert json.loads(p.expect("status_response").str())["enforcesSecureChat"] is True


@test()
def chat_who_has_no_key_says_nothing():
    """enforce-secure-profile (vanilla's default), where Mojang's keys are there: who has shown no key cannot speak, by no command
    either that says something, and is told why; everything else it may. With it off such words go out, as not secure - but who has a
    key signs. What is refused is not counted among what is said too quickly (ten lines at once are, and put out)."""
    with _chat_online(chat_spam_threshold_seconds=10) as (srv, mock):
        a, = _chat_join(srv, mock, "Alice")
        e, = _chat_join(srv, mock, "Eve", keys=False)
        assert set(a.signed.sessions) == {a.uuid}
        mark = len(e.chat)
        for _ in range(30):
            e.say("hello?")
        settle(a, e)
        _chat_told(e, "chat.disabled.missingProfileKey")
        assert len(e.chat) == mark + 30 and srv.read_log().count("Failed to update secure chat state for Eve") == 1
        e.command("me waves")                                   # (as a client sends it that has no key: signed by nothing)
        settle(a, e)
        _chat_told(e, "chat.disabled.missingProfileKey")
        e.send("chat_command", mc.mc_str("me waves"))          # ...and one that does not know that it could be
        settle(a, e)
        _chat_told(e, "chat.disabled.invalid_command_signature")
        assert _chat_new(a, e) == [[], []]
        assert run_command(e, "list")["said"][0]["translate"] == "commands.list.players"
        a.say("can you hear me?")
        assert _chat_new(a, e) == [[("Alice", "can you hear me?", "secure")]] * 2
        # Who has a key has to use it.
        a.send("chat", chat_body("unsigned", seen=a.signed.update()[1], stamp=int(time.time() * 1000)))
        settle(a, e)
        _chat_told(a, "chat.disabled.missingProfileKey")
        a.say("signed")
        assert _chat_new(a, e) == [[("Alice", "signed", "secure")]] * 2
        # Eve finds her key, and speaks.
        e.begin_chat_session(e.uuid, mock.key)
        e.say("at last")
        assert _chat_new(a, e) == [[("Eve", "at last", "secure")]] * 2

    with _chat_online(enforce_secure_profile="false") as (srv, mock):
        a, = _chat_join(srv, mock, "Alice")
        e, = _chat_join(srv, mock, "Eve", keys=False)
        assert not a.secure and not e.secure
        e.say("hello?")
        e.command("me waves")
        settle(e)       # (what two say at once has no order: it comes by two connections)
        a.say("hello")
        assert _chat_new(a, e) == [[("Eve", "hello?", "not secure"), ("Eve", "waves", "not secure"), ("Alice", "hello", "secure")]] * 2
        a.send("chat", chat_body("unsigned", seen=a.signed.update()[1], stamp=int(time.time() * 1000)))
        assert _chat_new(a, e) == [[], []]
        _chat_told(a, "chat.disabled.missingProfileKey")
        assert "[Not Secure] <Eve> hello?" in srv.read_log() and "[Not Secure] <Alice>" not in srv.read_log()


@test()
def chat_a_lie_is_told():
    """A signature that is not of these words, at this place, in this time: its sender is told, nobody hears it - nor anything that player
    says afterwards. A key that has run out is no reason to doubt what comes next. And who says of what it was shown what cannot be is put
    out."""
    with _chat_online() as (srv, mock):
        a, = _chat_join(srv, mock, "Alice")
        now = int(time.time() * 1000)

        def signs(content: str, says: str, index: int = 0, stamp: int = now, stamp_said: int | None = None, seen: list | None = None):
            """One who signs `content` at that place and time, having seen that, and then sends `says`."""
            def lie(c: Client):
                real, update = c.signed.update()
                signature = c.signed.key.sign(mc.chat_payload(c.uuid, c.signed.session, index, content, stamp, 7, seen or real), "sha256")
                c.send("chat", chat_body(says, signature, update, stamp if stamp_said is None else stamp_said, 7))
            return lie
        lies = {"another text": signs("yes", "no"), "a place further on": signs("yes", "yes", index=1),
                "another time": signs("yes", "yes", stamp_said=now + 5000), "something seen": signs("yes", "yes", seen=[A_SIGNATURE]),
                "noise": lambda c: c.send("chat", chat_body("yes", A_SIGNATURE, c.signed.update()[1], now))}
        for n, (what, lie) in enumerate(lies.items()):
            c, = _chat_join(srv, mock, f"Liar{n}")
            lie(c)
            settle(a, c)
            _chat_told(c, "chat.disabled.invalid_signature")
            c.say("honestly")
            settle(a, c)
            _chat_told(c, "chat.disabled.chain_broken")
            assert _chat_new(a, c) == [[], []], what
            c.close()

        # Older than what it said last.
        c, = _chat_join(srv, mock, "Mallory")
        c.say("now")
        c.say("before", stamp=now - 60_000)
        settle(a, c)
        _chat_told(c, "chat.disabled.out_of_order_chat")
        c.say("again")
        assert _chat_new(a, c) == [[("Mallory", "now", "secure")]] * 2
        _chat_told(c, "chat.disabled.chain_broken")
        c.close()
        # An argument of a command that is signed under another's name breaks it too.
        c, = _chat_join(srv, mock, "Trudy")
        c.command("me waves", action="waves")
        c.command("me bows", message="bows")
        settle(a, c)
        _chat_told(c, "chat.disabled.invalid_command_signature")
        c.say("again")
        assert _chat_new(a, c) == [[("Trudy", "waves", "secure")]] * 2
        _chat_told(c, "chat.disabled.chain_broken")
        c.close()
        # The key has run out: nobody is told a session, and it says nothing.
        c, = _chat_join(srv, mock, "Peggy", keys=False)
        c.begin_chat_session(c.uuid, mock.key, expires=now - 1000)
        c.say("late")
        settle(a, c)
        _chat_told(c, "chat.disabled.expiredProfileKey")
        assert c.uuid not in a.signed.sessions and _chat_new(a, c) == [[], []]
        c.close()

        # What it has seen: a line that was not there, one forgotten again, another checksum, more than there were.
        blind = {"a line it was not sent": lambda s: last_seen(0, 1, 0), "more than twenty": lambda s: last_seen(0, 1 << 20, 0),
                 "a checksum that is wrong": lambda s: last_seen(1, 1 << 19, mc.chat_checksum([s]) % 255 + 1),
                 "too far": lambda s: last_seen(3, 0, 0)}
        for n, (what, seen) in enumerate(blind.items()):
            c, = _chat_join(srv, mock, f"Blind{n}")
            a.say("look")
            assert _chat_new(a, c) == [[("Alice", "look", "secure")]] * 2
            mark = len(_chat_heard(a))
            c.send("chat", chat_body("x", A_SIGNATURE, seen(c.signed.last), now))
            assert _chat_put_out(c) == tr("multiplayer.disconnect.chat_validation_failed"), what
            settle(a)
            assert len(_chat_heard(a)) == mark
        c, = _chat_join(srv, mock, "Blind")
        a.say("look")
        _chat_new(a, c)
        c.say("seen")                                          # (acknowledged: it cannot be unseen)
        _chat_new(a, c)
        c.send("chat", chat_body("x", A_SIGNATURE, last_seen(0, 0, 0), now))
        assert _chat_put_out(c) == tr("multiplayer.disconnect.chat_validation_failed")


@test()
def chat_a_key_is_mojangs():
    """A session is taken with a key that Mojang signed for that player, until when it says: with another's, with nobody's, or with one that
    is older than what it had, its player is put out. The same key again changes nothing; a newer one begins a new chain, and everybody is
    told."""
    with _chat_online() as (srv, mock):
        a, = _chat_join(srv, mock, "Alice")
        until = int(time.time() * 1000) + 3600_000
        key = mc.RsaKey.of("Bob")

        def signed(uuid: str, by: mc.RsaKey, expires: int = until) -> bytes:
            return by.sign(bytes.fromhex(uuid) + struct.pack(">q", expires) + key.spki, "sha1")
        wrong = {"another player's": lambda u: signed(a.uuid, mock.key), "nobody's": lambda u: signed(u, key), "noise": lambda u: bytes(512),
                 "nothing": lambda u: b"", "of another time": lambda u: signed(u, mock.key, until + 1)}
        for n, (what, make) in enumerate(wrong.items()):
            c, = _chat_join(srv, mock, f"Mallory{n}", keys=False)
            c.begin_chat_session(c.uuid, mock.key, key, until, signature=make(c.uuid))
            assert _chat_put_out(c) == tr("multiplayer.disconnect.invalid_public_key_signature"), what
        # What is no key at all is a packet that cannot be read.
        c, = _chat_join(srv, mock, "Trent", keys=False)
        c.send("chat_session_update", bytes(16) + struct.pack(">q", until) + varint(294) + bytes(294) + varint(512) + bytes(512))
        assert _chat_put_out(c)["translate"] == "disconnect.genericReason"

        b, = _chat_join(srv, mock, "Bob", keys=False)
        b.begin_chat_session(b.uuid, mock.key, key, until)
        b.say("one")
        # The same key under another session: nobody is told, and his chain goes on where it was.
        settle(a, b)    # (his packets and her ping come by two connections: her first answer may be ahead of his key)
        told = dict(a.signed.sessions[b.uuid])
        was = b.signed.session, b.signed.index
        b.begin_chat_session(b.uuid, mock.key, key, until)
        b.signed.session, b.signed.index = was
        b.say("two")
        assert _chat_new(a, b) == [[("Bob", "one", "secure"), ("Bob", "two", "secure")]] * 2
        assert a.signed.sessions[b.uuid] == told
        # A new one, as a client gets every other day.
        b.begin_chat_session(b.uuid, mock.key, None, until + 1000)
        b.say("three")
        assert _chat_new(a, b) == [[("Bob", "three", "secure")]] * 2
        assert a.signed.sessions[b.uuid] != told and [e[1]["index"] for e in a.chat if e[0] == "player"] == [0, 1, 0]
        # ...and one that ends sooner.
        b.begin_chat_session(b.uuid, mock.key, None, until)
        assert _chat_put_out(b) == tr("multiplayer.disconnect.expired_public_key")


@test()
def chat_commands_are_signed():
    """/say, /me, /msg, /teammsg: the message is an argument that is signed by its name, and comes with that signature - what a selector in
    it became beside it -, to one, to a team and to all, in the one chain that its player's chat is in too. What stands behind `execute
    run` no client signs: it is nobody's words."""
    with _chat_online() as (srv, mock):
        a, b, c = _chat_join(srv, mock, "Alice", "Bob", "Carol")
        srv.console("op Alice")
        pass_ticks((a,), lambda got: a.permission_level == 4)

        def kinds(who: Client, n: int) -> list:
            return [(m["type"], (m["target"] or {}).get("text")) for kind, m, *_ in who.chat if kind == "player"][-n:]
        a.command("say hear me", message="hear me")
        a.command("me yawns", action="yawns")
        assert _chat_new(a, b, c) == [[("Alice", "hear me", "secure"), ("Alice", "yawns", "secure")]] * 3
        assert kinds(b, 2) == [(CHAT_TYPE["say_command"], None), (CHAT_TYPE["emote_command"], None)]
        # What a selector becomes is shown instead of it, and what was signed is what was typed.
        a.command("say hello @s", message="hello @s")
        (got,), _, _ = _chat_new(a, b, c)
        assert got[1]["extra"][0]["text"] == "Alice" and got[2] == "secure"
        assert [e[1]["content"] for e in b.chat if e[0] == "player"][-1] == "hello @s"
        # To one: and back to who said it, the same signature a second time. Carol, who missed one, does not mind.
        b.command("msg Alice psst", message="psst")
        assert _chat_new(a, b, c) == [[("Bob", "psst", "secure")]] * 2 + [[]]
        assert kinds(a, 1) == [(CHAT_TYPE["msg_command_incoming"], None)] and kinds(b, 1) == [(CHAT_TYPE["msg_command_outgoing"], "Alice")]
        b.command("tell Bob note to self", message="note to self")
        assert _chat_new(a, b, c) == [[], [("Bob", "note to self", "secure")] * 2, []]
        b.say("aloud")
        assert _chat_new(a, b, c) == [[("Bob", "aloud", "secure")]] * 3
        # To all by name: three echoes.
        a.command("msg @a all of you", message="all of you")
        assert [len(x) for x in _chat_new(a, b, c)] == [4, 1, 1]
        # To a team.
        for line in ("team add reds", "team join reds Alice", "team join reds Bob"):
            a.send("chat_command", mc.mc_str(line))
        settle(a, b, c)
        b.command("teammsg go", message="go")
        assert [[h[1:] for h in x] for x in _chat_new(a, b, c)] == [[("go", "secure")]] * 2 + [[]]
        c.say("what?")
        settle(c)       # (whose line is read first is nobody's to say, of two connections)
        b.say("nothing")
        assert [[h[1:] for h in x] for x in _chat_new(a, b, c)] == [[("what?", "secure"), ("nothing", "secure")]] * 3
        # No client signs these, and nobody is held to it.
        a.send("chat_command", mc.mc_str("execute in overworld run say from afar"))
        assert [h[1:] for h in _chat_new(a, b, c)[2]] == [("from afar", "nobody's")]
        # One signature too many.
        a.command("say one", message="one", other="two")
        settle(a, b, c)
        _chat_told(a, "chat.disabled.invalid_command_signature")
        assert _chat_new(a, b, c) == [[], [], []]


@test()
def chat_goes_through_dimensions():
    """What is signed in one dimension is read in the other two, and a player that goes from one to another in the middle of it all takes
    everything along: its chain, the numbers its client has, what it was sent and has not answered to. A key that somebody takes over
    there is known here, and to who joins."""
    with _chat_online() as (srv, mock):
        a, b, c = everybody = _chat_join(srv, mock, "Alice", "Bob", "Carol")
        for name in ("Alice", "Carol"):
            srv.console(f"op {name}")
        pass_ticks(tuple(everybody), lambda got: a.permission_level == c.permission_level == 4)

        def all_hear(*lines: tuple) -> None:
            """Each of these says that, and all three hear all of it."""
            for who, text in lines:
                who.say(text)
            names = {id(a): "Alice", id(b): "Bob", id(c): "Carol"}
            want = [(names[id(who)], text, "secure") for who, text in lines]
            for x in everybody:
                pass_ticks(tuple(everybody), lambda got, x=x: len(_chat_heard(x)) - getattr(x, "chat_read", 0) >= len(want))
                got = _chat_new(x)[0]
                assert sorted(got) == sorted(want), (names.get(id(x)), got)

        def goes(who: Client, name: str, to: str) -> None:
            who.order = []
            who.send("chat_command", mc.mc_str(f"execute in minecraft:{to} run tp {name} 8.5 70 8.5"))
            crossed(who)
            who.order = None
            who.send("player_loaded")
        all_hear((a, "one"), (b, "two"), (c, "three"))
        goes(c, "Carol", "the_nether")
        all_hear((c, "from below"), (a, "from above"))
        all_hear((b, "I heard both"), (c, "so did I"), (c, "and again"))
        # Alice follows while Bob goes on talking: she misses nothing, and nothing twice.
        a.order = []
        a.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Alice 8.5 70 8.5"))
        for n in range(6):
            b.say(f"on her way {n}")
            settle(b, ticks=1)
        crossed(a)
        a.order = None
        a.send("player_loaded")
        b.say("are you there?")
        want = [("Bob", f"on her way {n}", "secure") for n in range(6)] + [("Bob", "are you there?", "secure")]
        pass_ticks(tuple(everybody), lambda got: all(len(_chat_heard(x)) - x.chat_read >= len(want) for x in everybody))
        assert _chat_new(*everybody) == [want] * 3
        all_hear((a, "here"), (c, "me too"), (b, "good"))
        # She gets another key in the nether: Bob is told in the overworld, and so is Dave, who joins him there.
        a.begin_chat_session(a.uuid, mock.key, None, int(time.time() * 1000) + 72 * 3600_000)
        all_hear((a, "with a new key"), (b, "I see"))
        d, = _chat_join(srv, mock, "Dave")
        assert d.signed.sessions.keys() == {a.uuid, b.uuid, c.uuid, d.uuid}
        a.say("hello Dave")
        pass_ticks((a, b, c, d), lambda got: _chat_heard(d))
        assert _chat_new(d) == [[("Alice", "hello Dave", "secure")]]
        _chat_new(a, b, c)
        # A team is of every dimension.
        for line in ("team add reds", "team join reds Alice", "team join reds Bob"):
            a.send("chat_command", mc.mc_str(line))
        pass_ticks((a, b, c, d), lambda got: len(b.teams.get("reds", {"members": ()})["members"]) == 2)
        a.command("teammsg to the reds", message="to the reds")
        pass_ticks((a, b, c, d), lambda got: len(_chat_heard(b)) > b.chat_read)
        assert [[h[1:] for h in x] for x in _chat_new(a, b, c, d)] == [[("to the reds", "secure")]] * 2 + [[], []]
        for line in ("team leave Alice", "team leave Bob"):
            a.send("chat_command", mc.mc_str(line))
        pass_ticks((a, b, c, d), lambda got: not b.teams["reds"]["members"])
        # ...and back, with everything she was told meanwhile.
        goes(a, "Alice", "overworld")
        all_hear((a, "back"), (b, "welcome"), (c, "alone here"))
        assert not {"error", "not secure"} & set(a.signed.trust + b.signed.trust + c.signed.trust + d.signed.trust)
        assert all(h[2] != "nobody's" for x in everybody for h in _chat_heard(x))


@test()
def chat_a_whisper_crosses():
    """A whisper to somebody in another dimension comes with its proof, and so does its echo. With what is said to everybody right in front of
    it and behind it, with what others whisper meanwhile, with a line that waits for whom it names: every client reads all of it, none
    finds an error in it - what comes to it behind a later line of the same player is nobody's words there -, and the player is
    believed as before."""
    with _chat_online() as (srv, mock):
        a, b, c = everybody = tuple(_chat_join(srv, mock, "Alice", "Bob", "Carol"))
        srv.console("op Carol")
        pass_ticks(everybody, lambda got: c.permission_level == 4)
        c.order = []
        c.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Carol 8.5 70 8.5"))
        crossed(c)
        c.order = None
        c.send("player_loaded")
        _chat_new(*everybody)
        a.command("msg Carol alone", message="alone")
        pass_ticks(everybody, lambda got: len(_chat_heard(c)) > c.chat_read and len(_chat_heard(a)) > a.chat_read)
        assert _chat_new(*everybody) == [[("Alice", "alone", "secure")], [], [("Alice", "alone", "secure")]]
        first = {id(x): len(_chat_heard(x)) for x in everybody}
        for n in range(8):
            a.say(f"before {n}")
            a.command(f"msg Carol psst {n}", message=f"psst {n}")
            a.command(f"msg Bob hey {n}", message=f"hey {n}")
            a.say(f"after {n}")
        heard = lambda x: _chat_heard(x)[first[id(x)]:]  # noqa: E731
        pass_ticks(everybody, lambda got: len(heard(c)) >= 24 and len(heard(b)) >= 24 and len(heard(a)) >= 32)
        texts = lambda x: sorted(h[1] for h in heard(x))  # noqa: E731
        both = [f"{when} {n}" for n in range(8) for when in ("before", "after")]
        assert texts(c) == sorted(both + [f"psst {n}" for n in range(8)]), _chat_heard(c)
        assert texts(b) == sorted(both + [f"hey {n}" for n in range(8)]), _chat_heard(b)
        assert texts(a) == sorted(both + [f"{word} {n}" for n in range(8) for word in ("psst", "hey")]), _chat_heard(a)
        # Two whispers on their way at once, their echoes with them, and Bob's to Alice in between.
        _chat_new(*everybody)
        a.command("msg Carol one", message="one")
        a.command("msg Bob two", message="two")
        b.command("msg Alice three", message="three")
        pass_ticks(everybody, lambda got: len(_chat_heard(a)) - a.chat_read >= 3 and len(_chat_heard(c)) > c.chat_read)
        assert [sorted(h[1] for h in x) for x in _chat_new(*everybody)] == [["one", "three", "two"], ["three", "two"], ["one"]]
        # A line that names whoever there is waits for what the other dimensions know of them; what is said meanwhile does not.
        srv.console("op Alice")
        pass_ticks(everybody, lambda got: a.permission_level == 4)
        for n in range(4):
            a.command("say to @a[limit=1]", message="to @a[limit=1]")
            a.say(f"at once {n}")
        pass_ticks(everybody, lambda got: all(len(_chat_heard(x)) - x.chat_read >= 8 for x in everybody))
        for got in _chat_new(*everybody):
            assert len(got) == 8 and [h[1] for h in got if isinstance(h[1], str)] == [f"at once {n}" for n in range(4)], got
        for x in everybody:
            assert not {"error", "not secure"} & set(x.signed.trust), x.signed.trust
        a.say("still me")
        pass_ticks(everybody, lambda got: len(_chat_heard(c)) > c.chat_read)
        assert _chat_new(*everybody) == [[("Alice", "still me", "secure")]] * 3


@test()
def chat_a_new_key_on_the_way():
    """Somebody takes another key while who hears of it is between two dimensions, and while what was signed with the old one is on its way:
    whoever arrives knows the session there is, what came too late for it is nobody's words, and nothing is an error."""
    with _chat_online() as (srv, mock):
        a, b, c = everybody = tuple(_chat_join(srv, mock, "Alice", "Bob", "Carol"))
        for name in ("Alice", "Bob"):
            srv.console(f"op {name}")
        pass_ticks(everybody, lambda got: a.permission_level == b.permission_level == 4)
        until, keys = int(time.time() * 1000) + 72 * 3600_000, 0

        def another() -> None:
            nonlocal keys
            keys += 1
            a.begin_chat_session(a.uuid, mock.key, mc.RsaKey.of(f"Alice {keys}"), until + keys)

        def hear(n: tuple) -> list:
            pass_ticks(everybody, lambda got: all(len(_chat_heard(x)) - getattr(x, "chat_read", 0) >= k for x, k in zip(everybody, n)))
            return _chat_new(*everybody)
        for n in range(4):
            # Bob is on his way...
            b.order = []
            b.send("chat_command", mc.mc_str(f"execute in minecraft:{('the_nether', 'the_end')[n % 2]} run tp Bob 8.5 70 8.5"))
            if n % 2:
                pass_ticks((a, c), lambda got: True)
            a.say(f"the last {n}")
            another()
            a.say(f"the first {n}")
            crossed(b)
            b.order = None
            b.send("player_loaded")
            both = [("Alice", f"the last {n}", "secure"), ("Alice", f"the first {n}", "secure")]
            got = hear((2, 2, 2))
            assert got[0] == got[2] == both and got[1] in (both, [("Alice", f"the last {n}", "nobody's"), both[1]]), got
            # ...and there: a whisper to him has another way to go than her new session.
            a.command(f"msg Bob old {n}", message=f"old {n}")
            another()
            a.say(f"now {n}")
            a.command(f"msg Bob new {n}", message=f"new {n}")
            got = hear((3, 3, 1))
            assert sorted(h[1] for h in got[0]) == sorted(h[1] for h in got[1]) == [f"new {n}", f"now {n}", f"old {n}"], got
            assert got[2] == [("Alice", f"now {n}", "secure")]
            assert b.signed.sessions[a.uuid]["id"] == c.signed.sessions[a.uuid]["id"] == a.signed.session
            b.say(f"and I am here {n}")
            assert hear((1, 1, 1)) == [[("Bob", f"and I am here {n}", "secure")]] * 3
        for x in everybody:
            assert not {"error", "not secure"} & set(x.signed.trust), x.signed.trust


@test(heavy=True)
def chat_who_waits_at_a_portal():
    """Who waits for a portal's other side, while the nether is made, is told afterwards what everybody was: each line once, signed, and one
    player's in the order it said them - also where that one came by a quicker way meanwhile and went on talking there, or waited
    beside it, and what it said on the way is said when both are there."""
    with _chat_online(generate_nether_and_end="true", generate_structures="false") as (srv, mock):
        a, b, c, d = everybody = tuple(_chat_join(srv, mock, "Alice", "Bob", "Carol", "Dave"))
        for name in ("Alice", "Carol"):
            srv.console(f"op {name}")
        pass_ticks(everybody, lambda got: a.permission_level == c.permission_level == 4)

        def stands(name: str, who: Client, x: float) -> None:
            a.send("chat_command", mc.mc_str(f"tp {name} {x} -60 8.5"))
            pass_ticks(everybody, lambda got: any(cl is who and packet == "player_position" for cl, packet, _ in got) and
                       _chat_answers_teleport(who, got))

        def hears(*clients: Client, n: int) -> list:
            pass_ticks(clients, lambda got: all(len(_chat_heard(x)) - getattr(x, "chat_read", 0) >= n for x in clients), ticks=6000)
            return _chat_new(*clients)

        # Bob and Carol side by side in one portal: what she says while both wait, he hears when both are there.
        stands("Bob", b, 20.5)
        stands("Carol", c, 20.5)
        a.send("chat_command", mc.mc_str("setblock 20 -60 8 nether_portal"))
        pass_ticks((a,), lambda got: len(of_type(a, "kPlayer")) == 1)       # (Dave: the other two are nobody's now)
        for n in range(3):
            c.say(f"waiting {n}")
        assert "Carol arrives" not in srv.read_log(), "the other side was there at once: this says nothing"
        for x in (b, c):
            by_portal(x)
            x.send("player_loaded")
        want = [("Carol", f"waiting {n}", "secure") for n in range(3)]
        assert hears(*everybody, n=3) == [want] * 4

        # Dave waits alone, far off. Carol, who is home again, says something, follows by a command, and goes on where she is then.
        c.order = []
        c.send("chat_command", mc.mc_str("execute in minecraft:overworld run tp Carol 8.5 -50 8.5"))
        crossed(c)
        c.order = None
        c.send("player_loaded")
        stands("Dave", d, 4020.5)
        for _ in range(2000):       # (until the chunk that Dave has come to is there)
            mark = len(a.chat)
            a.send("chat_command", mc.mc_str("setblock 4020 -60 8 nether_portal"))
            pass_ticks((a,), lambda got: a.said(mark))
            if "commands.setblock.success" in str(a.said(mark)):
                break
        else:
            raise AssertionError(a.said(mark))
        c.order = []
        c.say("I am coming")
        c.send("chat_command", mc.mc_str("execute in minecraft:the_nether run tp Carol 8.5 100 8.5"))
        c.say("already here")
        crossed(c)
        c.order = None
        by_portal(d)        # (behind her, as a rule: the nether is made there first. What is heard is the same either way)
        d.send("player_loaded")
        c.send("player_loaded")
        assert hears(*everybody, n=2) == [[("Carol", "I am coming", "secure"), ("Carol", "already here", "secure")]] * 4
        c.say("and still me")
        assert hears(*everybody, n=1) == [[("Carol", "and still me", "secure")]] * 4


def _chat_answers_teleport(c: Client, got: list) -> bool:
    for cl, name, r in got:
        if cl is c and name == "player_position":
            accept_teleport(c, {"id": r.varint(), "pos": (r.f64(), r.f64(), r.f64()), "delta": (r.f64(), r.f64(), r.f64()),
                                "rot": (r.f32(), r.f32()), "relative": r.i32()})
    return True


@test()
def chat_said_before_a_key_was_shown():
    """Where chat is not enforced, what somebody says before it has shown its key is not signed. To a client that knows of its session by the time
    it is told such a line that would be a lie, and everything after it too: it is told it as nobody's words."""
    with _chat_online(enforce_secure_profile="false") as (srv, mock):
        a, b = everybody = tuple(_chat_join(srv, mock, "Alice", "Bob"))
        srv.console("op Bob")
        pass_ticks(everybody, lambda got: b.permission_level == 4)
        for n in range(6):
            name = f"Eve{n}"
            e, = _chat_join(srv, mock, name, keys=False)
            _chat_new(*everybody)
            b.order = []
            b.send("chat_command", mc.mc_str(f"execute in minecraft:{('the_nether', 'overworld')[n % 2]} run tp Bob 8.5 70 8.5"))
            if n % 3:
                pass_ticks((a,), lambda got: True, ticks=1)
            e.say("hi")
            e.begin_chat_session(e.uuid, mock.key, mc.RsaKey.of("Eve"))
            e.say("signed")
            crossed(b)
            b.order = None
            b.send("player_loaded")
            pass_ticks(everybody + (e,), lambda got: all(len(_chat_heard(x)) - x.chat_read >= 2 for x in everybody))
            got = _chat_new(*everybody)
            assert got[0] == [(name, "hi", "not secure"), (name, "signed", "secure")], got[0]
            assert got[1] in (got[0], [(name, "hi", "nobody's"), (name, "signed", "secure")]), got[1]
            e.say("again")
            pass_ticks(everybody + (e,), lambda got: all(len(_chat_heard(x)) > x.chat_read for x in everybody))
            assert _chat_new(*everybody) == [[(name, "again", "secure")]] * 2
            e.close()


@test()
def chat_one_key_after_another(srv: Server):
    """A client shows a key as it joins, and another every other day. One that shows a thousand is not listened to beyond the tenth - one line of
    the log says so -, not even where it is no key at all; and it plays on."""
    a = srv.client()
    join(a, "Alice")
    a.send("player_loaded")
    settle(a)
    key = mc.RsaKey.of("Alice").spki
    shown = bytes(16) + struct.pack(">q", 1 << 41) + varint(len(key)) + key + varint(512) + bytes(512)
    for _ in range(10):
        a.send_together(*[("chat_session_update", shown)] * 100)
        settle(a, ticks=1)
    a.send("chat_session_update", bytes(16) + struct.pack(">q", 1 << 41) + varint(294) + bytes(294) + varint(0))
    settle(a)
    log = srv.read_log()
    assert log.count("due to missing Services public key") == 10 and log.count("they are passed over") == 1, log[-600:]
    mark = len(a.chat)
    a.send("chat", chat_body("still here"))
    settle(a)
    assert spoken(a, mark) == [by_player("Alice", "still here")]


@test()
def chat_behind_a_proxy():
    """Behind a proxy that has asked Mojang who somebody is (Velocity), a player's key is held against the UUID that was forwarded. The first who
    come wait in their login until Mojang's keys are there, as in online mode: they are told that chat is enforced, and can speak."""
    mock = _ChatMojang()
    asked, go = threading.Event(), threading.Event()
    answer = mock.httpd.RequestHandlerClass.do_GET

    def slow(h):
        if h.path == "/publickeys":
            asked.set()
            go.wait(20)
        answer(h)
    mock.httpd.RequestHandlerClass.do_GET = slow
    srv = Server(EXE, services_server=mock.url, options=PROXY_VELOCITY)
    try:
        assert asked.wait(20)
        a, b = (_proxy_velocity(srv, _proxy_signed(_proxy_said(name, "203.0.113.7", props=[]))) for name in ("Alice", "Bob"))
        comes = threading.Thread(target=lambda: _chat_joins(a, mock, "Alice", online=False))
        comes.start()
        while a.state == "handshake":
            time.sleep(0.005)
        p = srv.client()        # (the server answers others meanwhile)
        p.handshake(1)
        p.send("status_request")
        assert json.loads(p.expect("status_response").str())["enforcesSecureChat"] is False
        assert comes.is_alive() and a.state == "login"
        go.set()
        comes.join(30)
        _chat_joins(b, mock, "Bob", online=False)
        settle(a, b)
        assert a.secure and b.secure and a.uuid == _proxy_uuid("Alice")
        a.say("hello")
        settle(a)
        b.say("hello yourself")
        assert _chat_new(a, b) == [[("Alice", "hello", "secure"), ("Bob", "hello yourself", "secure")]] * 2
    finally:
        go.set()
        code = srv.stop()
        mock.stop()
    assert code == 0, f"server exit code {code}\n{srv.read_log()}"


@test(slow=True)
def chat_who_never_answers_is_put_out():
    """Four thousand and ninety-six signed messages that a client has said nothing of are the most: the next is too much
    (sendPlayerChatMessage)."""
    with _chat_online() as (srv, mock):
        a, = _chat_join(srv, mock, "Alice", chat=1)             # (she reads none of it herself, nor does she have to answer)
        b, = _chat_join(srv, mock, "Bob")
        b.signed.answers = False
        most = 4096 - 20
        for n in range(most):
            a.say(f"{n}")
            if n % 200 == 199:
                settle(b, a, ticks=1)
        settle(a, b)
        assert b.chat_index == most
        a.say("one more")
        assert _chat_put_out(b) == tr("multiplayer.disconnect.too_many_pending_chats")


@test()
def chat_without_mojangs_keys():
    """A server that cannot get them goes on without: it enforces nothing and says so, players' keys are passed over, and what they say is not
    secure, signed or not. One that is stopped while somebody waits in the door for the answer stops."""
    for answer in ((500, "no"), (200, "{\"playerCertificateKeys\": [{\"publicKey\": \"none\"}]}")):
        with _chat_online(answer) as (srv, mock):
            a, b = _chat_join(srv, mock, "Alice", "Bob")
            assert not a.secure and not b.secure and mock.asked == 1
            assert a.signed.sessions == {} and "due to missing Services public key" in srv.read_log()
            a.say("hello")
            assert _chat_new(a, b) == [[("Alice", "hello", "not secure")]] * 2
    mock = _ChatMojang()
    waits, go = threading.Event(), threading.Event()
    answer = mock.httpd.RequestHandlerClass.do_GET

    def slow(h):
        if h.path == "/publickeys":
            waits.set()
            go.wait(20)
        with contextlib.suppress(OSError):      # (whoever asked has stopped by then, and hung up)
            answer(h)
    mock.httpd.RequestHandlerClass.do_GET = slow
    srv = Server(EXE, online_mode="true", session_server=mock.url, services_server=mock.url)
    try:
        assert waits.wait(20)
        c = srv.client()
        c.handshake(2)
        c.send("hello", mc.mc_str("Early") + bytes(16))
        c.answer_key("Early", c.expect("key"))
        deadline = time.time() + 20
        while not mock.requests:
            assert time.time() < deadline, "the session server was not asked"
            time.sleep(0.01)
        # (The door is behind the answer to `apply_options`; a status that is asked for after that shows that it was read.)
        assert c.expect("apply_options").u8() == mc.ENCRYPTION
        c.apply_options(mc.ENCRYPTION, "options_applied")
        other = srv.client()
        other.handshake(1)
        other.send("status_request")
        other.expect("status_response")
        assert not c.buf and not mc.select.select([c.sock], [], [], 0)[0], "somebody was let in before Mojang's keys were asked for"
    finally:
        code = srv.stop()
        go.set()
        mock.stop()
    assert code == 0, f"server exit code {code}\n{srv.read_log()}"
