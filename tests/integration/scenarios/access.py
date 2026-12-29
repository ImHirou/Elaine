# SPDX-License-Identifier: GPL-3.0-or-later
# Who may come in (docs/conventions/access.md): the bans, the whitelist, names that are not here, and the door in every order.


def _access_door(srv: Server) -> None:
    """The door has heard whatever was changed up to now: two lines of the console, the second of which goes through the hub in a pass that
    begins when the changes have been mailed - and is answered when that pass, and the door with it, is done (Hub::keep_access)."""
    srv.typed()
    srv.typed()


def _access_refused(srv: Server, name: str, ip: str = "127.0.0.1") -> dict:
    """A login that is turned away while it is one - no login_finished, no configuration: what it is told. (`ip`: whence it comes.) Once:
    a door that opens for a moment lets somebody in."""
    _access_door(srv)
    c = _access_from(srv, ip)
    try:
        c.login(name)
    except ConnectionRefusedError as e:
        c.expect_closed()
        return json.loads(str(e))
    finally:
        c.close()
    raise AssertionError(f"{name} is let in")


def _access_from(srv: Server, ip: str) -> Client:
    """A client that connects from this address of the machine's own (all of 127.0.0.0/8 are)."""
    connect = socket.create_connection
    socket.create_connection = lambda to, timeout=None: connect(to, timeout=timeout, source_address=(ip, 0))
    try:
        return srv.client()
    finally:
        socket.create_connection = connect


def _access_join(srv: Server, *names: str, ip: str = "127.0.0.1") -> list:
    out = []
    for name in names:
        c = _access_from(srv, ip)
        join(c, name)
        c.send("player_loaded")
        out.append(c)
    return out


def _access_says(c: Client, line: str, n: int = 1) -> list:
    """What a command answers, `n` messages and whatever comes in the three ticks behind them - but for what other operators, the
    console among them, are said to have done."""
    mark, seen = len(c.chat), []
    c.send("chat_command", mc.mc_str(line))

    def own() -> list:
        return [m for m in c.said(mark) if not (isinstance(m, dict) and m.get("translate") == "chat.type.admin")]

    def done(got: list) -> bool:
        seen.append(len(own()))
        return len(seen) > 3 and seen[-4] >= n
    pass_ticks((c,), done)
    return own()


def _access_operator(srv: Server, c: Client, name: str) -> None:
    srv.console(f"op {name}")
    pass_ticks((c,), lambda got: c.permission_level == 4)
    c.mark_chat_read()


def _access_put_out(c: Client):
    """The reason a player is disconnected with, after whatever it was still to read."""
    while True:
        name, r = c.recv()
        if name == "keep_alive":
            c.send("keep_alive", r.take(8))
        if name == "disconnect":
            why = r.nbt()
            c.expect_closed()
            c.close()
            return why


def _access_stays(*clients: Client) -> None:
    pass_ticks(clients, lambda got, n=[0]: n.append(0) or len(n) > 8)


def _access_dashed(name: str, uid: str | None = None) -> str:
    u = uid or mc.offline_uuid(name)
    return "-".join((u[:8], u[8:12], u[12:16], u[16:20], u[20:]))


def _access_lists(srv: Server, name: str) -> str:
    return os.path.join(os.path.dirname(srv.ops_file), name)


def _access_lists_dir(**files) -> str:
    """A directory with lists that are there before the server is: `banned_players=[...]`, or a text as it is."""
    where = tempfile.mkdtemp(prefix="lists-access-")
    for name, what in files.items():
        with open(os.path.join(where, name.replace("_", "-") + ".json" if name != "ops" else "ops.json"), "w", encoding="utf-8") as f:
            f.write(what if isinstance(what, str) else json.dumps(what))
    return where


def _access_date(seconds: float) -> str:
    """BanListEntry.DATE_FORMAT"""
    return time.strftime("%Y-%m-%d %H:%M:%S %z", time.localtime(seconds))


ACCESS_NO_REASON = tr("multiplayer.disconnect.banned.reason.default")


@test()
def access_a_ban_while_playing(srv: Server):
    """/ban puts out who is playing, with a reason that the next login is told; it is said once, listed, kept in banned-players.json as
    vanilla writes it, and undone by /pardon, whose suggestions are who is banned. Who is no operator has none of it."""
    a, b, c = _access_join(srv, "Alice", "Bob", "Carol")
    _access_operator(srv, a, "Alice")
    line = "ban Bob"
    assert _access_says(c, line, 2) == [failure(tr("command.unknown.command")), here(line, 0)]
    assert _access_says(a, "pardon Bob") == [failure(tr("commands.pardon.failed"))]
    assert _access_says(a, "banlist") == [tr("commands.banlist.none")]
    before = time.time()
    assert _access_says(a, 'ban bob for "that"') == [tr("commands.ban.success", "Bob", 'for "that"')]
    assert _access_put_out(b) == tr("multiplayer.disconnect.banned")
    assert _access_refused(srv, "Bob") == {"translate": "multiplayer.disconnect.banned.reason", "with": ['for "that"']}
    assert _access_says(a, "ban Bob") == [failure(tr("commands.ban.failed"))]
    assert _access_says(a, "ban Carol") == [tr("commands.ban.success", "Carol", ACCESS_NO_REASON)]
    assert _access_put_out(c) == tr("multiplayer.disconnect.banned")
    assert _access_refused(srv, "Carol") == {"translate": "multiplayer.disconnect.banned.reason", "with": [ACCESS_NO_REASON]}
    entries = [tr("commands.banlist.entry", "Bob", "Alice", 'for "that"'), tr("commands.banlist.entry", "Carol", "Alice", ACCESS_NO_REASON)]
    for line in ("banlist", "banlist players"):
        got = _access_says(a, line, 3)
        assert got[0] == tr("commands.banlist.list", 2) and sorted(got[1:], key=str) == sorted(entries, key=str), got
    assert _access_says(a, "banlist ips") == [tr("commands.banlist.none")]
    assert suggestions(a, "/pardon ") == (8, 0, ["Bob", "Carol"]) and suggestions(a, "/pardon b") == (8, 1, ["Bob"])

    def kept(now) -> bool:
        return isinstance(now, list) and sorted(e["name"] for e in now) == ["Bob", "Carol"]
    bans = {e["name"]: e for e in list_says(_access_lists(srv, "banned-players.json"), kept)}
    created = datetime.datetime.strptime(bans["Bob"].pop("created"), "%Y-%m-%d %H:%M:%S %z").timestamp()
    assert before - 2 < created < time.time() + 2, created
    assert bans["Bob"] == {"uuid": _access_dashed("Bob"), "name": "Bob", "source": "Alice", "expires": "forever", "reason": 'for "that"'}
    assert "reason" not in bans["Carol"]

    assert _access_says(a, "pardon Bob") == [tr("commands.pardon.success", "Bob")]
    assert _access_says(a, "pardon Bob") == [failure(tr("commands.pardon.failed"))]
    list_says(_access_lists(srv, "banned-players.json"), lambda now: [e["name"] for e in now] == ["Carol"])
    b, = _access_join(srv, "Bob")
    # A selector: whoever it names and is not banned yet - and whoever says it, last of all.
    assert _access_says(a, "ban @a[name=Nobody]") == [failure(tr("argument.entity.notfound.player"))]
    srv.console("ban @a")
    assert _access_put_out(b) == _access_put_out(a) == tr("multiplayer.disconnect.banned")
    assert _access_refused(srv, "Alice")["translate"] == "multiplayer.disconnect.banned.reason", "an operator is banned as anybody is"


@test()
def access_bans_that_were_there_before():
    """The files as somebody else's vanilla server left them: a ban that lasts until a date is told with it, one that is over lets in and
    goes, an entry that says of whom and nothing else holds. The door asks for the ban first, then the whitelist, then the address - and
    an operator passes the whitelist and nothing else. A list of bans that is cut short is no server."""
    until = time.time() + 5 * 86400
    who = {name: {"uuid": _access_dashed(name), "name": name} for name in ("Bob", "Carol", "Dave", "Olga", "Oleg")}
    lists = _access_lists_dir(
        banned_players=[who["Bob"] | {"created": _access_date(until - 9e5), "source": "Server", "expires": _access_date(until), "reason": "five days"},
                        who["Carol"] | {"created": _access_date(until - 9e5), "source": "Server", "expires": _access_date(time.time() - 60), "reason": "is over"},
                        who["Dave"], who["Olga"] | {"expires": "forever"}],
        banned_ips=[{"ip": "127.0.0.3", "expires": _access_date(until)}],
        whitelist=[who["Bob"], who["Carol"]],
        ops=[who["Olga"] | {"level": 4, "bypassesPlayerLimit": False}, who["Oleg"] | {"level": 4, "bypassesPlayerLimit": False}])
    told = time.strftime("%Y-%m-%d at %H:%M:%S %Z", time.localtime(int(until)))
    srv = None
    try:
        srv = Server(EXE, ops_file=os.path.join(lists, "ops.json"), white_list="true")
        bob = {"translate": "multiplayer.disconnect.banned.reason", "with": ["five days"],
               "extra": [{"translate": "multiplayer.disconnect.banned.expiration", "with": [told]}]}
        assert _access_refused(srv, "Bob") == bob and _access_refused(srv, "Bob", "127.0.0.3") == bob
        assert _access_refused(srv, "Dave") == _access_refused(srv, "Olga") == {"translate": "multiplayer.disconnect.banned.reason", "with": [ACCESS_NO_REASON]}
        assert _access_refused(srv, "Erin", "127.0.0.3") == tr("multiplayer.disconnect.not_whitelisted")
        address = {"translate": "multiplayer.disconnect.banned_ip.reason", "with": [ACCESS_NO_REASON],
                   "extra": [{"translate": "multiplayer.disconnect.banned_ip.expiration", "with": [told]}]}
        assert _access_refused(srv, "Carol", "127.0.0.3") == _access_refused(srv, "Oleg", "127.0.0.3") == address
        o, c = _access_join(srv, "Oleg", "Carol")
        assert _access_says(o, "pardon Carol") == [failure(tr("commands.pardon.failed"))]
        got = _access_says(o, "banlist", 5)
        assert got[0] == tr("commands.banlist.list", 4) and tr("commands.banlist.entry", "Dave", "(Unknown)", ACCESS_NO_REASON) in got and \
            tr("commands.banlist.entry", "127.0.0.3", "(Unknown)", ACCESS_NO_REASON) in got, got
        assert _access_says(o, "pardon Dave") == [tr("commands.pardon.success", "Dave")]
        list_says(os.path.join(lists, "banned-players.json"), lambda now: sorted(e["name"] for e in now) == ["Bob", "Olga"])
        assert srv.stop() == 0, srv.read_log()
        srv = None
        with open(os.path.join(lists, "banned-players.json")) as f:
            half = f.read()[:-20]
        with open(os.path.join(lists, "banned-players.json"), "w") as f:
            f.write(half)
        try:
            srv = Server(EXE, ops_file=os.path.join(lists, "ops.json"))
        except RuntimeError as e:
            assert "server exited with 1" in str(e) and "banned-players.json" in str(e), e
        else:
            raise AssertionError("it lets in who is banned")
        with open(os.path.join(lists, "banned-players.json")) as f:
            assert f.read() == half, "what could not be read is left to who wrote it"
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(lists, ignore_errors=True)


@test()
def access_an_address_is_banned(srv: Server):
    """/ban-ip by a player's name and by the address: who plays from there is named and put out, wherever it is by now, nobody comes in
    from there and everybody from elsewhere, until /pardon-ip; what is no address and nobody's name is refused."""
    a, = _access_join(srv, "Alice")
    b, c = _access_join(srv, "Bob", "Carol", ip="127.0.0.2")
    _access_operator(srv, a, "Alice")
    _access_stays(c)
    c.order = []
    srv.console("execute in minecraft:the_nether run tp Carol 8.5 80 8.5")
    crossed(c, said=False)
    assert _access_says(a, "ban-ip nobody") == [failure(tr("commands.banip.invalid"))]
    assert _access_says(a, "ban-ip 127.0.0.256") == [failure(tr("commands.banip.invalid"))]
    assert _access_says(a, "pardon-ip Bob") == [failure(tr("commands.pardonip.invalid"))]
    assert _access_says(a, "pardon-ip 127.0.0.2") == [failure(tr("commands.pardonip.failed"))]
    got = _access_says(a, "ban-ip bob enough", 2)
    names = {"text": "", "extra": [player_name("Bob"), {"text": ", ", "color": "gray"}, player_name("Carol")]}
    assert got == [tr("commands.banip.success", "127.0.0.2", "enough"), tr("commands.banip.info", 2, names)], got
    assert _access_put_out(b) == _access_put_out(c) == tr("multiplayer.disconnect.ip_banned")
    assert _access_refused(srv, "Dave", "127.0.0.2") == {"translate": "multiplayer.disconnect.banned_ip.reason", "with": ["enough"]}
    assert _access_says(a, "ban-ip 127.0.0.2") == [failure(tr("commands.banip.failed"))]
    b, = _access_join(srv, "Bob")
    assert _access_says(a, "ban-ip 127.0.0.9") == [tr("commands.banip.success", "127.0.0.9", ACCESS_NO_REASON)]
    assert _access_says(a, "banlist ips", 3)[0] == tr("commands.banlist.list", 2)
    assert suggestions(a, "/pardon-ip 1") == (11, 1, ["127.0.0.2", "127.0.0.9"])
    now = list_says(_access_lists(srv, "banned-ips.json"), lambda now: now and len(now) == 2)
    assert {e["ip"]: e.get("reason") for e in now} == {"127.0.0.2": "enough", "127.0.0.9": None}
    assert _access_says(a, "pardon-ip 127.0.0.2") == [tr("commands.pardonip.success", "127.0.0.2")]
    list_says(_access_lists(srv, "banned-ips.json"), lambda now: [e["ip"] for e in now] == ["127.0.0.9"])
    d, = _access_join(srv, "Dave", ip="127.0.0.2")
    _access_stays(a, b, d)


@test()
def access_the_whitelist():
    """/whitelist: who is added and taken off, listed and suggested; switched on it lets nobody in who is on neither list, and leaves who is
    in. It is on after a restart though server.properties says it is off - and what is written there since has the last word."""
    lists = _access_lists_dir()
    ops = os.path.join(lists, "ops.json")
    srv = None
    try:
        srv = Server(EXE, ops_file=ops)
        a, b, c = _access_join(srv, "Alice", "Bob", "Carol")
        _access_operator(srv, a, "Alice")
        assert _access_says(a, "whitelist list") == [tr("commands.whitelist.none")]
        assert _access_says(a, "whitelist off") == [failure(tr("commands.whitelist.alreadyOff"))]
        assert suggestions(a, "/whitelist add ")[2] == ["Alice", "Bob", "Carol"]
        assert _access_says(a, "whitelist add bob") == [tr("commands.whitelist.add.success", "Bob")]
        assert _access_says(a, "whitelist add Bob") == [failure(tr("commands.whitelist.add.failed"))]
        assert suggestions(a, "/whitelist add ")[2] == ["Alice", "Carol"] and suggestions(a, "/whitelist remove ")[2] == ["Bob"]
        assert _access_says(a, "whitelist list") == [tr("commands.whitelist.list", 1, "Bob")]
        assert _access_says(a, "whitelist remove Carol") == [failure(tr("commands.whitelist.remove.failed"))]
        assert _access_says(a, "whitelist on") == [tr("commands.whitelist.enabled")]
        assert _access_says(a, "whitelist on") == [failure(tr("commands.whitelist.alreadyOn"))]
        _access_stays(a, b, c)                                 # (enforce-whitelist is off)
        list_says(_access_lists(srv, "access.json"), bool)
        c.close()
        pass_ticks((a,), lambda got: any(name == "player_info_remove" for _, name, _ in got))
        assert _access_refused(srv, "Carol") == tr("multiplayer.disconnect.not_whitelisted")
        assert list_says(_access_lists(srv, "whitelist.json"), bool) == [{"uuid": _access_dashed("Bob"), "name": "Bob"}]
        assert srv.stop() == 0, srv.read_log()

        srv = Server(EXE, ops_file=ops)                 # (white-list=false)
        assert _access_refused(srv, "Carol") == tr("multiplayer.disconnect.not_whitelisted")
        a, b = _access_join(srv, "Alice", "Bob")               # an operator, and who is on it
        assert _access_says(a, "whitelist off") == [tr("commands.whitelist.disabled")]
        list_says(_access_lists(srv, "access.json"), lambda now: now["white-list"] is False)
        _access_join(srv, "Carol")
        assert srv.stop() == 0, srv.read_log()

        srv = Server(EXE, ops_file=ops, white_list="true")
        assert _access_refused(srv, "Carol") == tr("multiplayer.disconnect.not_whitelisted"), "the setting was changed behind the command"
        assert srv.stop() == 0, srv.read_log()
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(lists, ignore_errors=True)


@test(enforce_whitelist="true")
def access_the_whitelist_is_enforced(srv: Server):
    """enforce-whitelist: switched on, or with somebody taken off it, or an operator that is none any more, whoever is not on the list is
    put out, in the nether too - an operator that is not on it as well (kickUnlistedPlayers asks the list alone), which may come back."""
    a, b, c, d = _access_join(srv, "Alice", "Bob", "Carol", "Dave")
    _access_operator(srv, a, "Alice")
    _access_operator(srv, d, "Dave")
    _access_stays(c)
    c.order = []
    srv.console("execute in minecraft:the_nether run tp Carol 8.5 80 8.5")
    crossed(c, said=False)
    for name in ("Alice", "Bob"):
        assert _access_says(a, f"whitelist add {name}") == [tr("commands.whitelist.add.success", name)]
    assert _access_says(a, "whitelist on") == [tr("commands.whitelist.enabled")]
    why = tr("multiplayer.disconnect.not_whitelisted")
    assert _access_put_out(c) == _access_put_out(d) == why
    _access_stays(a, b)
    assert _access_refused(srv, "Carol") == why
    d, = _access_join(srv, "Dave")
    _access_stays(a, b, d)
    assert _access_says(a, "deop Dave") == [tr("commands.deop.success", "Dave")]
    assert _access_put_out(d) == why and _access_refused(srv, "Dave") == why
    assert _access_says(a, "whitelist remove Bob") == [tr("commands.whitelist.remove.success", "Bob")]
    assert _access_put_out(b) == why
    # Somebody writes into the file, and has it read: who is not in it goes, who is may come.
    list_says(_access_lists(srv, "whitelist.json"), lambda now: [e["name"] for e in now] == ["Alice"])
    with open(_access_lists(srv, "whitelist.json"), "w") as f:
        json.dump([{"uuid": _access_dashed(name), "name": name} for name in ("Alice", "Carol")], f)
    for _ in range(50):         # (it is read by a worker: what is on it is there some loops behind the answer)
        assert _access_says(a, "whitelist reload") == [tr("commands.whitelist.reloaded")]
        listed = _access_says(a, "whitelist list")[0]["with"]
        if listed[0] == 2:
            break
    assert listed[0] == 2 and sorted(listed[1].split(",")) == ["Alice", "Carol"], listed
    c, = _access_join(srv, "Carol")
    with open(_access_lists(srv, "whitelist.json"), "w") as f:
        json.dump([{"uuid": _access_dashed("Alice"), "name": "Alice"}], f)
    assert _access_says(a, "whitelist reload") == [tr("commands.whitelist.reloaded")]
    assert _access_put_out(c) == why
    _access_stays(a)


@test()
def access_it_is_one_server(srv: Server):
    """What is said in one dimension holds in all: a ban typed in the nether puts out who is in the overworld, `@a` is whoever is online
    anywhere, and what one game's commands say of the lists another's do."""
    a, b, c = _access_join(srv, "Alice", "Bob", "Carol")
    _access_operator(srv, a, "Alice")
    cross_over(a, "execute in minecraft:the_nether run tp @s 8.5 80 8.5")
    got = sorted(_access_says(a, "whitelist add @a", 3), key=str)
    assert got == [tr("commands.whitelist.add.success", name) for name in ("Alice", "Bob", "Carol")], got
    srv.console("whitelist list")
    log = srv.wait_log("There are 3 whitelisted player(s): ")
    assert all(name in log.rsplit("whitelisted player(s): ", 1)[1] for name in ("Alice", "Bob", "Carol"))
    assert _access_says(a, "ban Bob") == [tr("commands.ban.success", "Bob", ACCESS_NO_REASON)]
    assert _access_put_out(b) == tr("multiplayer.disconnect.banned")
    srv.console("banlist")
    srv.wait_log("Bob was banned by Alice")
    assert _access_refused(srv, "Bob")["translate"] == "multiplayer.disconnect.banned.reason"
    # From the overworld's console, about who is in the nether.
    srv.console("ban Alice")
    assert _access_put_out(a) == tr("multiplayer.disconnect.banned")
    assert _access_refused(srv, "Alice")["translate"] == "multiplayer.disconnect.banned.reason"
    _access_stays(c)


@test()
def access_an_operator_comes_into_a_full_server():
    """bypassesPlayerLimit of ops.json: whoever has it finds a seat in a full server, an operator without it does not."""
    who = {name: {"uuid": _access_dashed(name), "name": name, "level": 4} for name in ("Olga", "Oleg")}
    lists = _access_lists_dir(ops=[who["Olga"] | {"bypassesPlayerLimit": True}, who["Oleg"] | {"bypassesPlayerLimit": False}])
    srv = None
    try:
        srv = Server(EXE, ops_file=os.path.join(lists, "ops.json"), max_players=1)
        a, = _access_join(srv, "Alice")
        assert _access_refused(srv, "Oleg") == tr("multiplayer.disconnect.server_full")
        o, = _access_join(srv, "Olga")
        assert _access_says(o, "list")[0]["with"][:2] == [2, 1]
        assert _access_refused(srv, "Bob") == tr("multiplayer.disconnect.server_full")
        _access_stays(a, o)
        assert srv.stop() == 0, srv.read_log()
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(lists, ignore_errors=True)


class _AccessMojang(MockSessionServer):
    """...and api.mojang.com, whom only the names are asked of: it knows Carol, and `open` holds it up."""

    def __init__(self):
        super().__init__()
        outer, handler = self, self.httpd.RequestHandlerClass
        self.names, self.open = [], threading.Event()
        self.open.set()
        session = handler.do_GET

        def do_GET(h):
            if not h.path.startswith("/users/profiles/minecraft/"):
                return session(h)
            outer.names.append(h.path[len("/users/profiles/minecraft/"):])
            outer.open.wait(20)
            who = h.path[len("/users/profiles/minecraft/"):]
            known = who in ("carol", "mallory")     # (of whom it says that she is Alice, whoever that is)
            body = json.dumps({"id": "c" * 32, "name": "Carol"} if who == "carol" else {"id": "d" * 32, "name": "Alice"} if known
                              else {"errorMessage": "Couldn't find any profile"}).encode()
            h.send_response(200 if known else 404)
            h.send_header("Content-Length", str(len(body)))
            h.end_headers()
            h.wfile.write(body)
        handler.do_GET = do_GET


@test()
def access_a_name_is_asked_for_once():
    """Online, a name that has not been here is Mojang's to know: the command waits for the answer and the game does not; what is known is
    in usercache.json and is not asked for again - who has joined never is -, and whom Mojang does not know does not exist. A UUID is a
    name that is nobody's."""
    mock = _AccessMojang()
    srv = Server(EXE, online_mode="true", session_server=mock.url, profile_server=mock.url)
    try:
        a = srv.client()
        join(a, "Alice", online=True)
        a.send("player_loaded")
        _access_operator(srv, a, "Alice")
        assert mock.names == []
        mock.open.clear()
        mark = len(a.chat)
        a.send("chat_command", mc.mc_str("ban CAROL for later"))
        deadline = time.time() + 20
        while not mock.names:
            assert time.time() < deadline, "nobody was asked"
            time.sleep(0.01)
        _access_stays(a)
        assert a.said(mark) == [] and mock.names == ["carol"]
        mock.open.set()
        pass_ticks((a,), lambda got: a.said(mark), ticks=4000)
        assert a.said(mark) == [tr("commands.ban.success", "Carol", "for later")]
        assert _access_says(a, "ban Carol") == [failure(tr("commands.ban.failed"))]
        assert _access_says(a, "whitelist add alice") == [tr("commands.whitelist.add.success", "Alice")]
        assert mock.names == ["carol"], mock.names
        assert list_says(_access_lists(srv, "banned-players.json"), bool)[0]["uuid"] == _access_dashed("", "c" * 32)
        known = list_says(_access_lists(srv, "usercache.json"), lambda now: now and len(now) == 2)
        assert {e["name"]: e["uuid"] for e in known} == {"Carol": _access_dashed("", "c" * 32), "Alice": _access_dashed("online:Alice")}
        for name in ("Nobody", "nobody"):
            mark = len(a.chat)
            a.send("chat_command", mc.mc_str(f"op {name}"))
            pass_ticks((a,), lambda got: a.said(mark), ticks=4000)
            assert a.said(mark) == [failure(tr("argument.player.unknown"))]
        assert mock.names == ["carol", "nobody", "nobody"]
        assert _access_says(a, "pardon " + _access_dashed("", "c" * 32)) == [failure(tr("argument.player.unknown"))]
        assert len(mock.names) == 3
        # An answer about somebody else is nobody's: Alice is who she was.
        mark = len(a.chat)
        a.send("chat_command", mc.mc_str("op Mallory"))
        pass_ticks((a,), lambda got: a.said(mark), ticks=4000)
        assert a.said(mark) == [failure(tr("argument.player.unknown"))]
        assert _access_says(a, "whitelist remove Alice") == [tr("commands.whitelist.remove.success", "Alice")]
    finally:
        mock.open.set()
        code = srv.stop()
        mock.stop()
        assert code == 0, f"server exit code {code}\n{srv.read_log()}"


@test()
def access_a_name_nobody_came_with(srv: Server):
    """Offline, a name is its own profile, as it is written: who has never been here is banned before it comes. A UUID in place of a name is
    a name."""
    a, = _access_join(srv, "Alice")
    _access_operator(srv, a, "Alice")
    assert _access_says(a, "ban Zoe") == [tr("commands.ban.success", "Zoe", ACCESS_NO_REASON)]
    assert _access_refused(srv, "Zoe") == {"translate": "multiplayer.disconnect.banned.reason", "with": [ACCESS_NO_REASON]}
    assert _access_says(a, "pardon zoe") == [tr("commands.pardon.success", "Zoe")]
    list_says(_access_lists(srv, "banned-players.json"), lambda now: now == [])
    _access_join(srv, "Zoe")
    uid = _access_dashed("Alice")
    assert _access_says(a, f"ban {uid}") == [tr("commands.ban.success", uid, ACCESS_NO_REASON)]
    _access_stays(a)


@test()
def access_a_player_has_taken_another_name():
    """Who comes back under another name is said to have been known by the old one (PlayerList.placeNewPlayer)."""
    lists = _access_lists_dir(usercache=[{"uuid": _access_dashed("Bob"), "name": "Robert", "expiresOn": _access_date(time.time() + 1e6)},
                                  {"uuid": _access_dashed("Carol"), "name": "CAROL", "expiresOn": _access_date(time.time() + 1e6)}])
    srv = None
    try:
        srv = Server(EXE, ops_file=os.path.join(lists, "ops.json"))
        a, = _access_join(srv, "Alice")
        mark = len(a.chat)
        b, c = _access_join(srv, "Bob", "Carol")

        def came() -> list:
            return [m[1] for m in a.chat[mark:] if m[0] == "system" and isinstance(m[1], dict) and m[1].get("translate", "").startswith("multiplayer.player.joined")]
        pass_ticks((a,), lambda got: len(came()) == 2)
        yellow = {"color": "yellow"}
        assert came() == [tr("multiplayer.player.joined.renamed", player_name("Bob"), "Robert") | yellow,
                          tr("multiplayer.player.joined", player_name("Carol")) | yellow], came()
        assert srv.stop() == 0, srv.read_log()
        srv = None
    finally:
        if srv:
            srv.stop()
        shutil.rmtree(lists, ignore_errors=True)


def _access_asked(mock: _AccessMojang, name: str) -> None:
    deadline = time.time() + 20
    while name not in mock.names:
        assert time.time() < deadline, f"nobody asked who {name} is: {mock.names}"
        time.sleep(0.01)


def _access_online(srv: Server, *names: str) -> list:
    out = []
    for name in names:
        c = srv.client()
        join(c, name, online=True)
        c.send("player_loaded")
        out.append(c)
    return out


def _access_own(c: Client, mark: int) -> list:
    """What was said to this player of what it did itself."""
    return [m for m in c.said(mark) if not (isinstance(m, dict) and m.get("translate") == "chat.type.admin")]


@test()
def access_lines_about_a_name_keep_their_order():
    """While Mojang is asked who somebody is, every line about who may come in waits behind that one, whoever typed it: `/op`, `/deop`, `/ban`,
    `/pardon` of one name end as they were typed, with one question asked. Other commands do not wait. A player may have eight waiting."""
    mock = _AccessMojang()
    srv = Server(EXE, online_mode="true", session_server=mock.url, profile_server=mock.url)
    try:
        a, = _access_online(srv, "Alice")
        _access_operator(srv, a, "Alice")
        mock.open.clear()
        mark = len(a.chat)
        for line in ("op Carol", "deop Carol", "ban Carol", "pardon Carol", "whitelist add Alice", "ban-ip 127.0.0.9", "op Nobody", "banlist"):
            a.send("chat_command", mc.mc_str(line))
        a.send("chat_command", mc.mc_str("ban Alice"))              # the ninth
        a.send("chat_command", mc.mc_str("time query gametime"))
        _access_asked(mock, "carol")
        pass_ticks((a,), lambda got: len(_access_own(a, mark)) >= 2)
        srv.console("whitelist add Carol")
        srv.typed()
        _access_stays(a)
        said = _access_own(a, mark)
        assert said[0] == failure("Too many lines wait for Mojang to say who somebody is: this one is not done"), said
        assert len(said) == 2 and said[1]["translate"] == "commands.time.query.gametime", said
        assert "Added Carol to the whitelist" not in srv.read_log()
        mock.open.set()
        pass_ticks((a,), lambda got: len(_access_own(a, mark)) >= 11, ticks=4000)
        assert _access_own(a, mark)[2:] == [
            tr("commands.op.success", "Carol"), tr("commands.deop.success", "Carol"), tr("commands.ban.success", "Carol", ACCESS_NO_REASON),
            tr("commands.pardon.success", "Carol"), tr("commands.whitelist.add.success", "Alice"), tr("commands.banip.success", "127.0.0.9", ACCESS_NO_REASON),
            failure(tr("argument.player.unknown")), tr("commands.banlist.list", 1), tr("commands.banlist.entry", "127.0.0.9", "Alice", ACCESS_NO_REASON)
        ], _access_own(a, mark)
        srv.wait_log("Added Carol to the whitelist")
        assert sorted(mock.names) == ["carol", "nobody"], mock.names
        assert _access_says(a, "banlist players") == [tr("commands.banlist.none")]
        assert [e["name"] for e in list_says(srv.ops_file, bool)] == ["Alice"]
        _access_stays(a)
    finally:
        mock.open.set()
        code = srv.stop()
        mock.stop()
        assert code == 0, f"server exit code {code}\n{srv.read_log()}"


@test()
def access_a_line_that_waited_has_the_rights_there_are():
    """A line that waited for Mojang is run with what rights its player has by then: who is an operator no more is told that it is no command,
    who is banned does nothing more, nor does who has left and is no operator any more."""
    mock = _AccessMojang()
    srv = Server(EXE, online_mode="true", session_server=mock.url, profile_server=mock.url)
    try:
        a, b, d = _access_online(srv, "Alice", "Bob", "Dave")
        for c, name in ((a, "Alice"), (b, "Bob"), (d, "Dave")):
            _access_operator(srv, c, name)
            # (From the nether: what is typed on the console is the overworld's, and does not wait behind these.)
            cross_over(c, "execute in minecraft:the_nether run tp @s 8.5 80 8.5")
        mock.open.clear()
        mark = len(a.chat)
        a.send("chat_command", mc.mc_str("op Carol"))
        _access_asked(mock, "carol")
        b.send("chat_command", mc.mc_str("ban Carol"))
        d.send("chat_command", mc.mc_str("whitelist add Carol"))
        _access_stays(a, b, d)
        since = len(srv.read_log())
        d.close()
        srv.wait_log("Dave left", since=since)
        srv.console("deop Dave")
        srv.console("deop Alice")
        pass_ticks((a, b), lambda got: a.permission_level == 0)
        srv.console("ban Bob")
        _access_put_out(b)
        _access_door(srv)
        assert _access_own(a, mark) == []
        mock.open.set()
        pass_ticks((a,), lambda got: len(_access_own(a, mark)) >= 2, ticks=4000)
        line = "op Carol"
        assert _access_own(a, mark) == [failure(tr("command.unknown.command")), here(line, 0)]
        srv.wait_log("Alice has fewer rights than when this was typed, and it is run with those: /op Carol")
        srv.wait_log("not done, for Bob has been banned meanwhile: /ban Carol")
        srv.wait_log("not done, for Dave has left, and is no operator any more: /whitelist add Carol")
        assert srv.stop() == 0, srv.read_log()
        log = srv.read_log()
        assert "Made Carol a server operator" not in log and "Banned Carol" not in log and "Added Carol" not in log
    finally:
        mock.open.set()
        code = srv.stop()
        mock.stop()
        assert code == 0, f"server exit code {code}\n{srv.read_log()}"


@test()
def access_a_ban_stands_though_its_operator_has_left():
    """An operator types `/ban` and closes the game before Mojang has said who that is: it is done all the same. What it answers is in the log,
    and the other operators read it under that name."""
    mock = _AccessMojang()
    srv = Server(EXE, online_mode="true", session_server=mock.url, profile_server=mock.url)
    try:
        a, b = _access_online(srv, "Alice", "Bob")
        _access_operator(srv, a, "Alice")
        _access_operator(srv, b, "Bob")
        mock.open.clear()
        a.send("chat_command", mc.mc_str("ban Carol for later"))
        a.send("chat_command", mc.mc_str("op Nobody"))
        _access_asked(mock, "carol")
        _access_stays(a)
        since, mark = len(srv.read_log()), len(b.chat)
        a.close()
        srv.wait_log("Alice left", since=since)
        assert "Banned Carol" not in srv.read_log()
        mock.open.set()
        banned = admin("Alice", tr("commands.ban.success", "Carol", "for later"))
        pass_ticks((b,), lambda got: banned in b.said(mark), ticks=4000)
        srv.wait_log("Alice typed this and has left since: /ban Carol for later")
        srv.wait_log("Banned Carol: for later", since=since)
        srv.wait_log("That player does not exist", since=since)      # (a failure is nobody else's to read, but the log's)
        kept = list_says(_access_lists(srv, "banned-players.json"), bool)
        assert [(e["uuid"], e["source"], e["reason"]) for e in kept] == [(_access_dashed("", "c" * 32), "Alice", "for later")], kept
        _access_stays(b)
    finally:
        mock.open.set()
        code = srv.stop()
        mock.stop()
        assert code == 0, f"server exit code {code}\n{srv.read_log()}"


@test()
def access_an_operator_who_has_crossed_is_told_there():
    """An operator types `/ban` and is in the nether by the time Mojang has said who that is: what came of it is said to that operator, there,
    and not to the log as of one who has left."""
    mock = _AccessMojang()
    srv = Server(EXE, online_mode="true", session_server=mock.url, profile_server=mock.url)
    try:
        a, = _access_online(srv, "Alice")
        _access_operator(srv, a, "Alice")
        mock.open.clear()
        a.send("chat_command", mc.mc_str("ban Carol for later"))
        _access_asked(mock, "carol")
        settle(a)
        a.order = []
        srv.console("execute in minecraft:the_nether run tp Alice 8.5 80 8.5")
        crossed(a, said=False)
        mark = len(a.chat)
        mock.open.set()
        banned = tr("commands.ban.success", "Carol", "for later")
        pass_ticks((a,), lambda got: banned in a.said(mark), ticks=4000)
        assert "has left since" not in srv.read_log()
        kept = list_says(_access_lists(srv, "banned-players.json"), bool)
        assert [(e["source"], e["reason"]) for e in kept] == [("Alice", "for later")], kept
    finally:
        mock.open.set()
        code = srv.stop()
        mock.stop()
        assert code == 0, f"server exit code {code}\n{srv.read_log()}"


@test()
def access_a_ban_typed_before_a_stop():
    """`/stop` behind lines that wait for Mojang: whoever is known without it - in usercache.json, online, by an address - is banned before
    the server ends, in the files too, and each line that could not be done is in the log, and told to who typed it."""
    lists = _access_lists_dir(usercache=[{"uuid": _access_dashed("Dave"), "name": "Dave", "expiresOn": _access_date(time.time() + 1e6)}])
    mock = _AccessMojang()
    srv = Server(EXE, ops_file=os.path.join(lists, "ops.json"), online_mode="true", session_server=mock.url, profile_server=mock.url)
    try:
        a, = _access_online(srv, "Alice")
        _access_operator(srv, a, "Alice")
        mock.open.clear()
        mark = len(a.chat)
        a.send("chat_command", mc.mc_str("op Griefer"))
        _access_asked(mock, "griefer")
        for line in ("ban Griefer for what he did", "ban Dave", "ban-ip 127.0.0.9", "whitelist add Alice", "stop"):
            srv.console(line)
        _access_put_out(a)
        srv.proc.wait(timeout=30)
        log = srv.read_log()
        assert srv.proc.returncode == 0, log
        for line in ("op Griefer", "ban Griefer for what he did"):
            assert f"the server stops, and this is not done: /{line}" in log, log
        assert _access_own(a, mark) == [failure("The server stops, and this is not done: /op Griefer")]
        for name, key, want in (("banned-players", "name", ["Dave"]), ("banned-ips", "ip", ["127.0.0.9"]), ("whitelist", "name", ["Alice"])):
            with open(os.path.join(lists, name + ".json")) as f:
                assert [e[key] for e in json.load(f)] == want, name
    finally:
        mock.open.set()
        srv.stop()
        mock.stop()
        shutil.rmtree(lists, ignore_errors=True)


@test(enforce_whitelist="true")
def access_nobody_goes_by_the_list_of_before(srv: Server):
    """whitelist.json is written by hand and read again, and in the same breath the whitelist is switched on: who is on the new list stays,
    though the old one had nobody."""
    a, b = _access_join(srv, "Alice", "Bob")
    with open(_access_lists(srv, "whitelist.json"), "w") as f:
        json.dump([{"uuid": _access_dashed("Alice"), "name": "Alice"}], f)
    srv.console("whitelist reload\nwhitelist on")
    assert _access_put_out(b) == tr("multiplayer.disconnect.not_whitelisted")
    _access_door(srv)
    _access_stays(a)
    assert _access_refused(srv, "Bob") == tr("multiplayer.disconnect.not_whitelisted")


@test()
def access_a_ban_finds_who_is_on_the_way(srv: Server):
    """Banned in the very loop that sends it to the nether, a player is put out all the same. (One that is in the mail between two dimensions:
    the unit suite HubAccess.) Banned between its login and the end of its configuration, one is told why and has not been here."""
    a, b = _access_join(srv, "Alice", "Bob")
    srv.console("execute in minecraft:the_nether run tp Bob 8.5 80 8.5\nban Bob")
    assert _access_put_out(b) == tr("multiplayer.disconnect.banned")
    assert _access_refused(srv, "Bob")["translate"] == "multiplayer.disconnect.banned.reason"
    c = srv.client()
    c.login("Carol")
    srv.console("ban Carol")
    _access_door(srv)
    mark = len(a.chat)
    c.configure(view_distance=2)
    assert _access_put_out(c) == {"translate": "multiplayer.disconnect.banned.reason", "with": [ACCESS_NO_REASON]}
    _access_stays(a)
    assert not [m for m in a.said(mark) if isinstance(m, dict) and m.get("translate") == "multiplayer.player.joined"]


@test()
def access_who_is_put_out_leaves_behind_the_answer(srv: Server):
    """Who is kicked or banned is told so at once, and is in the world until the tick comes to its connection: another line that comes
    with the first finds it there, whoever typed them reads what came of both, and then that it has left. (Until 26.4 it left on the spot,
    ahead of any answer: ServerCommonPacketListenerImpl.disconnect.)"""
    a, b, c = _access_join(srv, "Alice", "Bob", "Carol")
    make_op(srv, a, "Alice")
    for cl, name, line, success in ((b, "Bob", "kick Bob enough", "commands.kick.success"), (c, "Carol", "ban Carol enough", "commands.ban.success")):
        pass_ticks((a,), lambda _: cl.entity_id in a.entities)
        mark = len(a.chat)
        a.send_together(("chat_command", mc.mc_str(line)), ("chat_command", mc.mc_str(f"data get entity {name} foodLevel")))

        def heard() -> list:
            return [m[1].get("translate", m[1]) for m in a.chat[mark:] if m[0] == "system"]
        pass_ticks((a,), lambda _: "multiplayer.player.left" in heard() and cl.entity_id not in a.entities)
        assert heard() == [success, "commands.data.entity.query", "multiplayer.player.left"], heard()
        while cl.recv()[0] != "disconnect":
            pass
        cl.expect_closed()
